"""Opt-in loopback integration. Run python3 tests/live_sync.py [path/to/sync-probe].

Use only temporary authenticated instances and generated identities. The probe
receives credentials on stdin. Without a probe, validate the API assumptions only.
"""

import argparse
import base64
import copy
import http.client
import json
import os
import secrets
import signal
import socket
import subprocess
import tempfile
import time
import xml.etree.ElementTree as ET
from contextlib import contextmanager
from pathlib import Path


def unused_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


@contextmanager
def process(command, home, env):
    child = subprocess.Popen(command, cwd=home, env=env, start_new_session=True,
                             stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        yield child
    finally:
        if child.poll() is None:
            # Syncthing also starts a monitor in this private process group.
            os.killpg(child.pid, signal.SIGTERM)
            try:
                child.wait(timeout=5)
            except subprocess.TimeoutExpired:
                os.killpg(child.pid, signal.SIGKILL)
                child.wait(timeout=5)


def request(port, path, headers=None, method="GET"):
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=1)
    try:
        connection.request(method, path, "{}" if method == "POST" else None, headers or {})
        response = connection.getresponse()
        return response.status, response.read(65536), response.getheader("X-Rclone-Jobid")
    finally:
        connection.close()


def wait_until(child, ready):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        if child.poll() is not None:
            raise RuntimeError(f"Fixture exited during startup with code {child.returncode}")
        try:
            if ready():
                return
        except (ConnectionError, TimeoutError):
            pass
        time.sleep(0.1)
    raise TimeoutError("Fixture startup timed out")


def prepare_syncthing(home, env):
    config = home / "st"
    # Syncthing 2 removed the default folder and renamed the probing switch.
    help_text = subprocess.check_output(["syncthing", "generate", "--help"], cwd=home, env=env, timeout=10)
    flags = ["--no-port-probing"] if b"--no-port-probing" in help_text else ["--no-default-folder", "--skip-port-probing"]
    command = ["syncthing", "generate", f"--home={config}", *flags, "--gui-user=fixture", "--gui-password=-"]
    subprocess.run(command, cwd=home, env=env, check=True, timeout=10,
                   input=secrets.token_hex(24).encode() + b"\n", stdout=subprocess.DEVNULL)
    path = config / "config.xml"
    tree = ET.parse(path)
    root = tree.getroot()
    port = unused_port()
    root.find("gui/address").text = f"127.0.0.1:{port}"
    options = root.find("options")
    # Fail closed if generated configuration no longer matches this fixture.
    if len(options.findall("listenAddress")) != 1 or len(root.findall("device")) != 1 or root.findall("folder"):
        raise RuntimeError("Unexpected Syncthing defaults")
    if not root.findtext("gui/apikey") or not root.findtext("gui/password"):
        raise RuntimeError("Expected authenticated Syncthing GUI")
    options.find("listenAddress").text = "tcp://127.0.0.1:0"
    for flag in ("globalAnnounceEnabled", "localAnnounceEnabled", "natEnabled", "relaysEnabled",
                 "crashReportingEnabled", "startBrowser", "announceLANAddresses"):
        options.find(flag).text = "false"
    options.find("urAccepted").text = "-1"
    options.find("autoUpgradeIntervalH").text = "0"
    options.find("stunKeepaliveStartS").text = "0"
    # This additional identity exists only to ask for a disconnected peer.
    # No second Syncthing service runs and the device cannot connect.
    identity = home / "identity"
    subprocess.run(["syncthing", "generate", f"--home={identity}", *flags], env=env, cwd=home,
                   stdout=subprocess.DEVNULL, check=True, timeout=10)
    peer = ET.parse(identity / "config.xml").find("device")
    peer.find("paused").text = "true"
    peer.find("address").text = "tcp://127.0.0.1:0"
    root.append(peer)
    device = peer.attrib["id"]
    folders = ["fixture", "empty", "paused"]
    for name in folders:
        directory = home / name
        directory.mkdir()
        (directory / ".stfolder").mkdir()
        folder = copy.deepcopy(root.find("defaults/folder"))
        folder.attrib.update(id=name, path=str(directory))
        if name == "fixture":
            ET.SubElement(folder, "device", id=device)
        if name == "paused":
            folder.find("paused").text = "true"
        root.append(folder)
    (home / "fixture" / "sample").write_bytes(b"x" * 8192)
    tree.write(path)
    return dict(syncthingPort=port, key=root.findtext("gui/apikey"), folders=folders, device=device)


def inspect_syncthing(child, config):
    port = config["syncthingPort"]
    headers = {"X-API-Key": config["key"]}

    def status(folder):
        code, data, _ = request(port, f"/rest/db/status?folder={folder}", headers)
        if code == 200:
            return json.loads(data)
        return {}

    def scanned():
        sample = status("fixture")
        return (sample.get("globalBytes") == 8192 and sample.get("state") == "idle"
                and status("empty").get("state") == "idle")

    wait_until(child, scanned)
    assert request(port, "/rest/db/status?folder=fixture")[0] in (401, 403)
    assert status("fixture")["inSyncBytes"] == 8192 and status("empty")["globalBytes"] == 0
    code, body, _ = request(port, "/rest/db/completion?folder=paused", headers)
    assert code == 404 and body.strip() == b"folder is paused"
    assert request(port, "/rest/db/status?folder=missing", headers)[0] == 404
    for folder in ("fixture", "empty"):
        code, data, _ = request(port, f"/rest/db/completion?folder={folder}&device={config['device']}", headers)
        assert code == 200 and json.loads(data)["remoteState"] == "unknown"
    print("Syncthing local byte match, empty, paused, missing and disconnected peer checks passed")


def inspect_rclone(child, config, active):
    port = config["rclonePort"]
    auth = (config["username"] + ":" + config["password"]).encode()
    headers = {"Authorization": "Basic " + base64.b64encode(auth).decode(), "Content-Type": "application/json"}

    def ready():
        code, data, _ = request(port, "/core/stats", headers, "POST")
        if code != 200:
            return False
        stats = json.loads(data)
        return len(stats.get("transferring", [])) == int(active) and (not active or stats["bytes"] > 0)

    wait_until(child, ready)
    assert request(port, "/core/stats", method="POST")[0] in (401, 403)
    code, data, self_id = request(port, "/job/list", headers, "POST")
    assert code == 200
    jobs = json.loads(data)
    if "runningIds" in jobs:
        assert self_id and jobs["runningIds"] == [int(self_id)]
    else:
        assert jobs["jobids"]  # Historically includes completed calls as well.
    print("rclone", "transferring" if active else "idle", "with",
          "runningIds" if "runningIds" in jobs else "legacy jobids")
    return "runningIds" in jobs


def check_probe(probe, home, env, config, active, known_jobs):
    result = subprocess.run([probe], cwd=home, env=env, input=json.dumps(config).encode() + b"\n",
                            capture_output=True, timeout=12, check=True)
    basic = base64.b64encode((config["username"] + ":" + config["password"]).encode())
    for secret in (config["key"].encode(), config["password"].encode(), basic):
        assert secret not in result.stdout + result.stderr
    rows = json.loads(result.stdout)
    local = {row["folder"]: row for row in rows if row["source"] == "local"}
    assert local["fixture"]["state"] == "idle" and local["fixture"]["percent"] == 100
    assert local["empty"]["state"] == "idle" and "percent" not in local["empty"]
    assert local["paused"]["state"] == "paused" and "percent" not in local["paused"]
    peers = {row["folder"]: row for row in rows if row["source"] == "peer"}
    for folder in ("fixture", "empty"):
        assert peers[folder]["state"] == "unknown" and "percent" not in peers[folder]
    transfers, = (row for row in rows if row["source"] == "transfers")
    assert transfers["state"] == ("active" if active else "idle")
    assert transfers["transfers"] == int(active) and "percent" not in transfers
    assert (transfers["bytes"] > 0) == active
    jobs, = (row for row in rows if row["source"] == "jobs")
    assert jobs["state"] == ("idle" if known_jobs else "unknown")
    assert jobs.get("jobs") == (0 if known_jobs else None) and "percent" not in jobs
    print("Dashboard provider checks passed")


def run(home, probe):
    env = {"HOME": str(home), "PATH": os.environ["PATH"], "XDG_CONFIG_HOME": str(home / "config"),
           "XDG_DATA_HOME": str(home / "data"), "XDG_CACHE_HOME": str(home / "cache"),
           "XDG_STATE_HOME": str(home / "state"), "TMPDIR": str(home)}
    if "LD_LIBRARY_PATH" in os.environ:
        env["LD_LIBRARY_PATH"] = os.environ["LD_LIBRARY_PATH"]
    rc_config = ["--config", str(home / "rclone.conf")]
    for command in (["syncthing", "--version"], ["rclone", "version", *rc_config]):
        print(subprocess.check_output(command, cwd=home, env=env, timeout=10).decode().splitlines()[0])
    config = prepare_syncthing(home, env)
    source = home / "src"
    source.mkdir()
    (source / "transfer").write_bytes(b"y" * (4 << 20))
    command = ["syncthing", "serve", f"--home={home / 'st'}", "--no-browser", "--no-upgrade", "--no-restart"]
    with process(command, home, env) as st:
        inspect_syncthing(st, config)
        for active in (False, True):
            config.update(rclonePort=unused_port(), username="fixture", password=secrets.token_hex(24))
            rc_env = dict(env, RCLONE_RC_USER=config["username"], RCLONE_RC_PASS=config["password"])
            # Copy runs locally. No mutating requests go through RC.
            action = ["copy", str(source), str(home / "dst"), "--bwlimit", "256k", "--rc"] if active else ["rcd"]
            command = ["rclone", *action, *rc_config, "--rc-addr", f"127.0.0.1:{config['rclonePort']}"]
            with process(command, home, rc_env) as rc:
                known_jobs = inspect_rclone(rc, config, active)
                if probe:
                    check_probe(probe, home, env, config, active, known_jobs)


def terminate(signum, _frame):
    # Unwind process groups and temporary files on a normal CI timeout.
    raise SystemExit(128 + signum)


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, terminate)
    if not __debug__:
        raise RuntimeError("Run without -O so test assertions are enabled")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", nargs="?", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        run(Path(temp), args.probe.resolve() if args.probe else None)
