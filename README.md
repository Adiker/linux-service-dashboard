# Linux Service Dashboard

A local C++20 / Qt 6 Widgets system center for Linux desktops, including KDE Plasma on Wayland and X11. The interface supports English and Polish, grouped navigation, shared status data and optional modules.

Use **Storage**, **Incidents** and **Sync** on Overview to jump to the enabled modules. Leaving Storage cancels a scan and marks readings stale. Opening Incidents does not read the journal.

## What is included

| Area | Views |
|---|---|
| Dashboard | Overview cards, pinned items, items requiring attention and active collections |
| Services and tasks | System/user services, installed unloaded units, groups, timers, sockets, autostart and journal |
| Containers | Compose project → service → container hierarchy, health, ports, visible-page CPU/memory, logs and inspect; read-only images/volumes |
| Network and access | Interfaces, addresses, routes, DNS, transfer counters, all detected VPN/tunnels, read-only firewall zones and listening ports |
| Data and disks | Disk/partition inventory, capacity trends, storage pressure, block I/O, local/network/rclone mounts, manual SMART, history and opt-in scheduling |
| Backups and synchronization | Backup job outcomes and schedules, existing-repository Kopia snapshots, service and mount state, opt-in Syncthing byte progress and rclone RC activity |
| Hardware and session | CPU/RAM/swap/GPU/VRAM, short metric history, sensor units, audio, Bluetooth, power, printing and USB |
| Servers and sharing | Shared systemd/container status and user-configured panel links |
| Software and environments | Categorized XDG application catalog, native packages, Flatpak apps/runtimes, VM and tool inventories |
| Diagnostics and settings | Incident Center, bounded local application events, diagnostic report preview/export, module toggles, language, themes and refresh settings |

Ctrl+K searches pages and indexed entities. Searching at least two characters also initializes the application/package catalogs when needed. Catalogs otherwise load on entering their page or on explicit refresh. Select a row to see its fields; tables support filtering and sorting. New tree tables also allow column visibility from the header context menu.

Pin an item from its page or search results to keep it on the dashboard. Service groups and a scope selector allow personal views without restricting the shared service inventory.

In **Services and tasks → Services**, select a service and choose **Diagnose…**. The report shows its scope, canonical name, state, last transition, result, exit status or signal, restart count and direct relationships. For example, if a failed database appears under both `Requires` and `After`, check its failure first. An `After` entry alone only specifies order. A worker under `ConsistsOf` may follow the selected service through a restart.

This read-only snapshot cannot establish the sequence of events. It samples up to 16 directly related units in the same scope. **Refresh** takes a new sample. Closing cancels collection. Unloaded units have no live details and templates need an instance. The report does not load units, fetch logs or change services.

## Status and actions

Installed tools, configured entries, running processes and successful operations are separate observations:

- Stopped unused services/containers are not automatically alarms. A running container with an unhealthy check is flagged.
- A tunnel or NetworkManager activation does not prove reachability.
- A successful backup job does not verify backup integrity. Snapshot listing is not verification either.
- A running synchronization daemon or mounted cloud drive does not prove transfer completion.
- QEMU process detection does not prove guest health.
- A failed refresh of a shared status snapshot retains the previous data with an unavailable/stale indication and its last successful read time.

Service/container start, stop and restart and mount unmount keep confirmation dialogs. Critical session services and core system mountpoints are read-only. There are no bulk removals, package updates, volume pruning, backup restores, firewall/VPN edits, hardware tuning, remote monitoring server or dashboard login system.

Open specialist tools for configuration. Applications launch through their desktop entries using `gio`; the dashboard does not interpret desktop `Exec` commands. Local server/synchronization panel addresses are explicitly configured per selected item and must be HTTP(S) without credentials or query parameters.

### Storage pressure and I/O

Open **Data and disks → Storage pressure and I/O**. The explorer reads the mount list and block activity while visible. It does not visit mounted directories on discovery.

1. Select a local mount such as `/` and choose **Watch**. Check **Available** for the space ordinary users can still use. **Free** includes blocks withheld from them. **Inodes left** can run out on ext filesystems even with bytes to spare. A current reading at or below 5% available bytes or inodes on a writable mount contributes one attention item under the usual notification settings.
2. Check **Growth** during the remux or cache operation. Positive growth means less space available. The rate covers up to two minutes. An estimate appears only after at least five consistent samples over 30 seconds and only within a seven-day horizon. Cleanup, quotas, delayed allocation and other writers can change the result immediately.
3. Open **Block I/O** for reads, writes, operations per second, busy time and queue depth. The matching device number is highlighted. Device layers can describe the same I/O, so avoid adding a partition, a mapper and a disk together. Compare activity with system PSI. **Some** means one or more tasks stalled on I/O. **Full** means all non-idle tasks stalled together. These percentages are kernel averages over roughly ten seconds. No single metric identifies the cause.
4. To inspect space use, choose **Investigate**, enter a directory relative to that mount (for example `var/cache` on `/`) and press **Scan**. Entering `.` requires confirmation. The scan stops Watch and ranks up to 20 immediate folders by allocated blocks. It stops at eight levels, 50,000 entries or five seconds. **Cancel** retains the latest available partial result. No file contents are read and no cleanup is performed.

Repeat a complete scan of the same directory to see **Change**. It compares folders that appear in both rankings with matching names and inode numbers. A dash means no comparison is available. Leaving the page drops the comparison.

A scan is a point-in-time estimate. Files directly in the chosen folder appear separately. Sparse holes do not count, hard links count under the first name encountered and shared extents may count more than once. Permission errors, active writers and limits reduce coverage. The optional deleted-open check covers accessible descriptors of your user across the selected mount. Linux often restricts these checks. An empty result cannot rule out held space.

**Watch** samples one mount every five seconds. Changing the selection, leaving the page, starting a scan or losing access stops the watch. Cached readings are marked stale. Pinning a row or finding it with Ctrl+K uses the existing snapshot. Pins refer to the current mount instance and do not start a watch. A remount or reboot can invalidate them.

History defaults to memory. **Keep private history** enables an owner-only file in the application data directory. It stores timestamps, sizes and opaque identifiers for up to 16 mounts and 180 readings each. Records older than 24 hours are pruned on the next write. Reopen the same mount and choose **Watch** to resume after an app restart. Disabling persistence leaves saved data intact. Use **Clear history** to remove it explicitly.

Capacity and scans require Linux `openat2` with cached resolution and `statx` mount IDs. Supported candidates are block-backed ext2/3/4, XFS, F2FS, kernel NTFS/NTFS3, VFAT and exFAT mounts. Network, rclone, FUSE (including ntfs-3g), autofs, ambiguous paths and unsupported filesystems remain unprobed. A cache miss, inaccessible ancestor, older kernel or restrictive sandbox can make a local mount unavailable. Kernel block devices may themselves have remote backing. Missing counters or PSI appear as a dash.

## Incident Center

After a freeze and reboot, open **Diagnostics and settings → Incident Center**. Choose **List boots**, select **Boot -1** if available, then choose **Last 15 minutes** and **Read journal**. Presets end at the last readable entry of an earlier boot, or at the current time for **Current boot**. You can also select the last hour, the last 24 hours or a custom local time range. Use **Cancel** to stop a read. Changing the boot or time range or leaving the page also cancels an active request.

Start with the most frequent types in the summary. Filter by type and select a row to see the first and last messages, repeat count, nearby events and suggested checks. Use **Evidence** or press **Enter** on a row to jump to the details. The table shows local time with the time zone. With the table focused, use **Ctrl+Up** for earliest first or **Ctrl+Down** for latest first in boot order, even if the wall clock changed. Nearby events of other types within three minutes on either side indicate correlation only. Opening a related live module shows current state and cannot reconstruct past measurements.

The timeline separates kernel OOM kills from userspace [systemd-oomd](https://www.freedesktop.org/software/systemd/man/latest/systemd-oomd.service.html) actions. It also flags kernel lockups and panics, GPU hangs, resets and device loss, disk I/O errors, NVMe/ATA faults, USB resets and disconnects, mount and service failures, process exits, scheduled restarts, segfaults and boot markers. A GPU reset alone cannot establish hardware failure. For `ENOSPC`, open **Storage pressure and I/O** from the evidence pane to inspect current usage. Check inodes and resource limits as well as free space.

**Coverage.** The page runs [journalctl](https://www.freedesktop.org/software/systemd/man/latest/journalctl.html) only on request, with your existing permissions. It offers no repair actions. It lists up to 32 boots and reads the newest entries first, up to 4096 records or 4 MiB with a 10-second timeout. If the result is cut short, set an earlier end time to see older entries. Some versions silently omit inaccessible entries. Earlier boots may be missing because of journal [storage and retention settings](https://www.freedesktop.org/software/systemd/man/latest/journald.conf.html). A freeze may leave no final message, and an empty timeline cannot rule out a failure.

**Privacy.** Local evidence can contain sensitive text. The dashboard keeps it in memory and never adds it to application events or the general diagnostic report. **Preview JSON…** covers **all types from this read**, including those hidden by the filter. It shows standard type codes, counts, a partial-read flag and exact timestamps. It omits messages, sources, boot IDs and cursors. Review the times before sharing. Only **Save JSON…** writes a local, owner-only file.

## Monitor synchronization

Open **Backups and synchronization → Synchronization and cloud drives → Monitoring…**. In Polish, use **Monitorowanie…**. Local monitoring is off by default. The API client does not discover daemons, ports, accounts or folders. Service and mount rows still work independently.

**Use only a trusted local HTTP endpoint on 127.0.0.1.** Confirm the port belongs to your service. HTTP sends credentials without encryption and the service may grant them full control. The dashboard uses fixed status requests only. It cannot verify the identity of a process that takes over the port. Keep authentication enabled. If your service requires HTTPS, leave monitoring off. Panel addresses are separate browser shortcuts.

1. On **Syncthing**, enter the GUI HTTP port, one folder ID per line (up to 32) and the API key from your own Syncthing GUI. The form accepts folder IDs of 1–64 ASCII letters, digits, periods, underscores or hyphens. For a second perspective, enter one full peer device ID. The dashboard asks the local instance about that device and never contacts it.
2. On **rclone RC**, use an existing local RC server's HTTP port, username and password. The server must belong to the rclone process you want to monitor. A separate RC daemon has its own statistics.
3. Save one provider at a time. Reopen **Monitoring…** to set up the other. Select a row to see its source, last sample and counters. Pin the row for quick access on the overview or find it with Ctrl+K.

The dashboard saves ports and IDs in local settings. Credentials stay in process memory for this session. Restarting the app or disabling the synchronization module clears them. Re-enter them to resume polling. **Forget** removes the selected provider's monitoring settings without changing either service or any file. Closing to the tray keeps the session running.

| Reading | How to interpret it |
|---|---|
| Syncthing · Local | **Byte match** is the share of the cluster index's bytes matching this folder locally. Scanning, waiting, syncing, idle and errors are separate observations. Check pending items, deletions and receive-only changes in the details. |
| Syncthing · Peer | The local service's estimate for that device and folder. A disconnected peer or a version without confirmed sharing has no current percentage. Sharing alone says nothing about active transfers. |
| rclone RC | Active transfers and checks belong to the whole process. Bytes and errors are cumulative. Other active RC calls exclude this poll when the server can identify them. Older servers may show **Unknown**. |
| Service or mount | Only the observed service or filesystem state. No completion estimate. |

A dash means there is no reliable measurement, including when a folder has zero global bytes. A measured 0% is shown explicitly. Even 100% byte match does not verify every device or every change. No transfer speed or ETA is inferred.

When a read fails, **Stale** identifies retained data and its previous timestamp. The current meter disappears. Other sources can still update. For **Access denied**, check the service and re-enter credentials. For **Unavailable** or **Timed out**, verify the port and service. A redirect is blocked, oversized responses are rejected and invalid data is never shown as progress. The dashboard does not retry rejected credentials automatically. See [API semantics and test fixtures](ARCHITECTURE.md#synchronization-evidence) for version and size limits.

## Build

Arch/EndeavourOS build dependencies:

```bash
sudo pacman -S qt6-base qt6-tools curl cmake gcc
```

Debian/Ubuntu build dependencies:

```bash
sudo apt install qt6-base-dev qt6-base-dev-tools qt6-tools-dev qt6-tools-dev-tools libcurl4-openssl-dev cmake g++
```

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
build/linux-service-dashboard
```

`linux-service-dashboard --version` prints the version and configured Git revision without needing a display. Dirty builds are identified. About is available in the tray menu.

## Optional runtime tools

Missing tools, inaccessible daemons and permission failures are reported in the relevant view. The dashboard never installs tools automatically.

| Integration | Tools |
|---|---|
| Services/tasks | systemd DBus, `systemctl`, `journalctl`; structured task views require systemctl JSON support |
| Incident Center | Local `journalctl` with JSON output and read access to the relevant entries |
| Containers | `docker` with a usable local/user-configured context; Compose metadata comes from labels |
| Network | NetworkManager DBus / `nmcli`, `ip`, `ss`, `firewall-cmd` |
| Disks/mounts/sensors | `lsblk`, `findmnt`, `umount`, `smartctl`, `sensors` |
| Backups | Existing systemd jobs; `kopia` or the CLI bundled with KopiaUI |
| Synchronization | Optional existing [Syncthing REST API](https://docs.syncthing.net/dev/rest.html) and [rclone RC](https://rclone.org/rc/) on loopback |
| Session hardware | `pw-dump`, `bluetoothctl`, `upower`, optional `powerprofilesctl`, `lpstat`, `lsusb` |
| Packages/VMs | Pacman, dpkg-query or RPM; optional Flatpak and VBoxManage; QEMU process inventory |
| GUI launch | `gio` (`glib2` on Arch; `libglib2.0-bin` on Debian), installed specialist applications |

Kopia snapshots requires selecting an existing repository configuration. Reads close stdin, avoid keyring authentication and do not persist credentials. An inaccessible repository stays unknown/unavailable. Creating/connecting/restoring repositories is left to KopiaUI. Timeshift restore stays in Timeshift.

## Install and desktop integration

Before replacing an existing installation, retain its binary/install prefix and QSettings file for rollback. Build and test the candidate first.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DLSD_INSTALL_POLKIT_POLICY_SYSTEM=ON
cmake --build build -j$(nproc)
sudo cmake --install build --prefix /usr/local
```

The install includes the binary, narrow SMART helper, polkit policy, desktop entry and hicolor icons. The desktop id is `io.github.Adiker.LinuxServiceDashboard`. Window/tray icons are embedded PNGs, so an uninstalled build also has an icon.

For `/usr/local`, polkit loads policies from `/usr/share/polkit-1/actions`; enable `LSD_INSTALL_POLKIT_POLICY_SYSTEM` as above. For staged/relocatable installs, leave it off to place policy files under the chosen prefix. The policy is generated at install time for that prefix, and the helper path resolves relative to the application.

Before the first SMART read, disks show **Not checked**. Use **Check SMART** for the selected disk or **Check All SMART** for all listed disks; **Refresh** updates inventory only. The initial state returns after an application restart unless a manual or opted-in scheduled read runs. Health read errors remain distinct (permission denied, authorization failed, unavailable or check failed), with per-disk details on the health tooltip. History is retained.

SMART first uses the user's permissions, then the installed narrow `pkexec` helper when required. Manual batches share one authorization request. The helper only accepts validated disk paths and SMART read operations. The application does not request or store sudo passwords.

## Settings and privacy

Settings retain the `LocalTools` / `Linux Service Dashboard` QSettings identity. Migration is additive: service groups, mount profiles, table layouts, SMART history and theme remain. Theme values are `System`, `Light`, `Dark`, `OLED`; language selection takes effect after restart.

Regular enabled-module status refresh defaults to 30 seconds. Performance and container resource sampling run every two seconds only on their visible page. SMART is manual unless its minimum-five-minute opt-in schedule is enabled. Disabling a module skips its collection; derived service views indicate unavailable sources rather than claiming cached state is fresh.

Desktop notifications are off by default. When enabled, attention increases are deduplicated and rate limited. Local events retain at most 1000 standardized entries and never store raw command arguments/output. Diagnostic export has a preview and only includes version/platform metadata, module availability/counts/timestamps and error flags. It excludes settings values, raw logs, paths, account names, device identities and network addresses. Newly saved mount profiles omit inline password options; existing profiles are not rewritten.

## Validation and limits

CTest covers parsers, command timeouts/output limits, scoped fallbacks, backup evidence, XDG precedence, sorted selection, settings migration, safe reports and navigation in both languages. UI tests use temporary settings and never invoke destructive actions or automatic SMART checks.

```bash
QT_QPA_PLATFORM=offscreen timeout 3s build/linux-service-dashboard
QT_QPA_PLATFORM=minimal timeout 3s build/linux-service-dashboard
```



For `/usr/local`, polkit loads policies from `/usr/share/polkit-1/actions`; enable `LSD_INSTALL_POLKIT_POLICY_SYSTEM` as above. For staged/relocatable installs, leave it off to place policy files under the chosen prefix. The policy is generated at install time for that prefix, and the helper path resolves relative to the application.

### Distro packages

- Arch Linux 0.2.0: copy `packaging/PKGBUILD` into an empty directory. With `base-devel` installed, run `makepkg -s` there as an ordinary user. The recipe verifies a pinned source archive, builds the application and runs CTest. Inspect the package with `pacman -Qip` and `pacman -Qlp` before installing it with `pacman -U`.
- Debian/RPM: configure a Release build, then run `cpack -G DEB` or `cpack -G RPM` from the build directory. `cpack -G DEB` fills Qt library dependencies with `dpkg-shlibdeps`, which needs the `dpkg-dev` and `file` packages. `cpack -G RPM` needs `rpmbuild` from the `rpm` package.

```bash
sudo apt install dpkg-dev file
```

SMART first uses the user's permissions, then the installed narrow `pkexec` helper when required. Manual batches share one authorization request. The helper only accepts validated disk paths and SMART read operations, supporting both ATA attributes and NVMe health logs, with CSV export and history clearing in the SMART history dialog. The application does not request or store sudo passwords.

## Settings and privacy

Settings retain the `LocalTools` / `Linux Service Dashboard` QSettings identity. Migration is additive: service groups (add/rename/delete), mount profiles (save/remove, percent-encoded keys), table layouts, SMART history, window geometry, close-to-tray / start-minimized-to-tray options, and theme remain. Theme values are `System`, `Light`, `Dark`, `OLED` with theme-aware status badges; language selection takes effect after restart. Log viewing supports `Ctrl+F` search, monospace display, word-wrap toggle, copy, and save to file.

Regular enabled-module status refresh defaults to 30 seconds. Performance and container resource sampling run every two seconds only on their visible page. SMART is manual unless its minimum-five-minute opt-in schedule is enabled. Disabling a module skips its collection; derived service views indicate unavailable sources rather than claiming cached state is fresh.

Desktop notifications are off by default. When enabled, attention increases are deduplicated and rate limited. Local events retain at most 1000 standardized entries and never store raw command arguments/output. Diagnostic export has a preview and only includes version/platform metadata, module availability/counts/timestamps and error flags. It excludes settings values, raw logs, paths, account names, device identities and network addresses. Newly saved mount profiles omit inline password options; existing profiles are not rewritten.

## Validation and limits

CTest covers parsers, command timeouts/output limits, scoped fallbacks, backup evidence, XDG precedence, sorted selection, settings migration, safe reports and navigation in both languages. UI tests use temporary settings and never invoke destructive actions or automatic SMART checks.

```bash
QT_QPA_PLATFORM=offscreen timeout 3s build/linux-service-dashboard
QT_QPA_PLATFORM=minimal timeout 3s build/linux-service-dashboard
```

Exit 124 from these commands means the app remained alive until timeout. Also smoke-test a normal Wayland session and `QT_QPA_PLATFORM=xcb` when available. The application never forces a platform plugin or layer-shell.

Daemon configuration, synchronization control, backup verification and advanced GPU controls remain in their native tools. USB bridge SMART transports may need device-specific support. See [ARCHITECTURE.md](ARCHITECTURE.md) for internal contracts and [ROADMAP.md](ROADMAP.md) for delivery status.

Firewall inspection uses asynchronous DBus reads with a noninteractive polkit permission check for the same bus sender before each protected request. Missing authorization is reported in the view; open `firewall-config` explicitly to authenticate. Background refresh does not invoke `firewall-cmd`.
