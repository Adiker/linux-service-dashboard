# Architecture — Linux Service Dashboard

The application is a local C++20 / Qt 6 Widgets program with short-lived collector processes. It adds no network listener, account system or background daemon. `AGENTS.md` defines repository workflow and operational guardrails.

## Structure and data flow

- `src/core/`: shared snapshots, module descriptors, refresh coordination, settings/profile/history stores, bounded events and command execution.
- `src/services/`: native DBus/CLI providers, opt-in loopback API reads, structured inventories, bounded local-file discovery and specialist tool launching.
- `src/models/`: existing table models and stable row identities.
- `src/widgets/`: grouped navigation content, common tree-table pages, metric chart, existing disk/service/mount pages and dialogs.
- `src/utils/`: parsing helpers, table persistence and filter/detail/selection utilities.
- `translations/`: Qt Linguist Polish catalog; English is the source language.
- `tests/`: parser, runner, provider and UI/evidence regression targets.

`MainWindow` owns one `SystemCenter`. It builds pages from stable module IDs and a grouped sidebar. Existing pages borrow shared providers; overview/search use their published snapshots. There are no separate overview collectors.

1. A page or scheduler requests a module refresh.
2. Providers collect asynchronously with one in-flight request per context. The two optional synchronization endpoints have independent contexts.
3. `SystemCenter::publish` stores successful rows and their timestamp. Failure retains previous rows/time and marks them stale; partial initial data carries an error rather than a successful timestamp.
4. Visible pages render cached data. Hidden tree pages defer rendering until navigation, avoiding repeated catalog rebuilds.
5. Shared service/timer/mount/container data supplies backup, synchronization and server views. Source failures remain failures in derived views.
6. Explicit actions go through confirmations and provider validation. Typed outcomes produce standardized local events.

`CenterRecord` carries a stable ID, display cells, optional hierarchy, narrow action metadata and an attention flag. `CenterSnapshot` carries headers, rows, last successful read time and error. Search preserves destination module and entity identity. Favorites are cached in memory and persisted only on changes.

## Module registry and scheduling

`centerModules()` supplies IDs, translated titles/groups, required tool hints and on-demand flags. Tool availability does not imply configuration or a running service. Optional capabilities remain visible in settings. Tool checks include the packaged KopiaUI CLI.

Regular enabled-module refresh defaults to 30 seconds. App/package/autostart/VM/tool and image/volume/snapshot inventories are on demand. Global searches of at least two characters initialize uncached app/package catalogs. Metrics and Docker stats sample every two seconds only while their page/window is visible. Disabling a module prevents new collection. Derived pages do not enable disabled source collectors.

`CommandRunner` uses QProcess with closed stdin, stable command locale, timeout and bounded output. It deduplicates active contexts, caps each output stream at 2 MiB and retains at most 100 failure summaries without arguments/output. Truncated structured output is a failure. Logs can show retained stdout/stderr and the truncation marker. Shutdown disconnects completion callbacks before terminating owned collector processes; separately launched applications are not owned collectors.

## Providers and identities

### Incident Center

`SystemCenter` owns one `IncidentProvider`. The `incidents` module is on demand and excluded from generic refresh. Only **List boots** and **Read journal** on the visible, enabled `IncidentPage` start collection. A new query clears the previous result. Hiding the page cancels a pending read. The provider keeps one active job and at most one replacement, cancels superseded jobs and ignores their queued completions. A dedicated single-thread pool keeps journal reads independent of storage discovery and other global QtConcurrent tasks. The worker owns its `QProcess` and never accesses widgets.

- **Collection.** Qt Concurrent runs [journalctl](https://www.freedesktop.org/software/systemd/man/latest/journalctl.html) directly with closed stdin, a fixed locale, no pager and the user's privileges. Each operation has a 10-second deadline and a 16 KiB stderr cap. The boot list accepts JSON or the older UTC text table and keeps up to 32 boots within 64 KiB. Presets for earlier boots use the last entry time from that list. Reads select the current boot or a validated 32-digit hex ID and pass inclusive Unix seconds through `--since` and `--until`. The final second includes all its microseconds.
- **Limits.** The reader requests newest-first JSON with one extra row to detect truncation. It retains at most 4096 records and 4 MiB. If an older systemd rejects `--output-fields`, it retries without that option under the same deadline. Timeout, output overflow or cancellation kills the child. A partial read can still supply complete lines with a warning. Errors use fixed summaries. [systemd 257 enables quiet mode for JSON](https://github.com/systemd/systemd/blob/v257/src/journal/journalctl.c), so an otherwise successful query can omit inaccessible logs.
- **Evidence.** `IncidentTimeline.cpp` parses [journal fields](https://www.freedesktop.org/software/systemd/man/latest/systemd.journal-fields.html) off the GUI thread. It rejects records over 64 KiB, missing or invalid metadata, other boot IDs and unusable messages. It deduplicates by cursor and clips long messages at 4096 UTF-16 code units. Classification combines sender context with specific fields, manager message IDs or first-line markers. New or localized message formats can go unrecognized. A boot marker or journal corruption warning alone cannot establish an unexpected reboot.
- **Ordering.** Records sort by monotonic microseconds within one boot. The UI displays local wall time and uses monotonic values to sort the time columns. Repeats of the same type and source within 60 seconds of the first occurrence share a group with both endpoint messages and cursors. Details show up to six nearest groups of other types within ±3 minutes of the selected group. The type filter applies only to the table. Follow-up links navigate to enabled modules without issuing control or repair commands.

### Services and containers

`ServiceScope` / `ServiceRef` separate system and user managers. Service rows retain scope throughout filtering, search, journal and control. Asynchronous bounded `ListUnits` calls use the appropriate DBus connection; asynchronous systemctl fallback and unit-file enumeration include unloaded installed services. Groups filter locally and preserve missing watched-unit placeholders. An unqualified legacy group entry may match either scope; `user:` / `system:` disambiguates it.

Control verbs and unit names are validated. Critical session units are read-only. Tables use single-row selection; sorting/filtering map back to source identity before any action.

Docker ps uses an explicit JSON projection, avoiding full-format fields such as sizes and unrelated labels. It supplies Compose project/service labels, health, images and ports without reading container environments. Hierarchy is project → service → container, with a standalone group. Only running unhealthy containers are attention items. Stats are separate visible-page reads. Images/volumes are inventory only; actions remain per container and require confirmation.

### Network

NetworkManager active-connection and device properties use asynchronous bounded DBus calls. An escaping-aware nmcli fallback handles names containing colons. Kernel links provide external tunnel presence and merge by interface. Neither source verifies connectivity. The legacy single-VPN parser type remains for source/parser compatibility; UI consumes a collection.

Read-only ip JSON, DNS, firewall-zone and ss collections do not edit configuration or scan the network. Firewall inspection uses asynchronous DBus reads with a noninteractive polkit permission check for the same bus sender before each protected request. Missing authorization is reported in the view; open `firewall-config` explicitly to authenticate. Background refresh does not invoke `firewall-cmd`. Panel URLs are user-configured, indexed by hashed entity ID, and validated both on save and open. Credentials, query parameters and fragments are rejected.

### Storage, SMART and backups

Mount discovery lists relevant local/network filesystems and rclone without traversing their contents or triggering automount paths. Configured fstab/profile entries remain distinct from mounted entries; all occupied targets prevent an unrelated configured row from becoming an unmount action. Core system mountpoints and non-absolute targets are rejected. New profiles omit inline password options; existing settings are preserved.

Disk inventory uses lsblk. Manual SMART first tries user access, then a narrow installed helper through pkexec. A batch shares authorization. The helper accepts validated disk paths/transports and only SMART read operations; it cannot execute arbitrary shell, mount or write commands. Policy generation honors the install prefix, while the application resolves the helper relative to bindir.

The existing opt-in SMART schedule keeps its minimum five-minute interval and busy guard. History uses a unique serial when available, otherwise path. Shared overview SMART state is invalidated when the disk identity at a path changes. Unread disks start as `Not checked`; only completed reads populate health. Access/authorization/unavailable errors retain provider status and per-disk tooltip details, distinct from a reported disk failure. Inventory merges require matching identity and never transfer SMART data to a replacement at the same path.

Backup jobs read only whitelisted systemd outcome/exit/finish properties. Schedules match scope and timer activation target. A successful job or listed snapshot is never marked verified. Kopia only lists snapshots from an explicit existing config with closed stdin, keyring authentication disabled and credential persistence disabled. No repository is connected, initialized, restored or verified.

### Synchronization evidence

`SystemCenter` owns one `SyncProvider`. Saving a profile starts its first read. Subsequent `sync` refreshes use the existing scheduler or page action. `SyncView::compose` combines the latest samples with cached service and mount rows in one snapshot for the page, search and overview. Updating either inventory only rebuilds that projection. API row IDs combine the source kind with a hash of the port, folder and device. Unknown fields are ignored. Capabilities are determined from each response without an extra version or configuration request. Meter sorting uses the numeric byte match, with missing values last in both directions.

`Sync::Sample` separates read outcome, observed state, optional counters and local observation time. A failed read retains that row's last sample as stale and removes its current meter. Other rows can still advance. The module timestamp uses the oldest contributing successful read, retains the previous success on partial failure and stays unset while waiting for initial data or credentials. Among API rows, only fresh folder errors trigger attention. Service health, an idle process and even a full byte match cannot certify synchronization.

- [Syncthing folder status](https://docs.syncthing.net/rest/db-status-get.html) uses `GET /rest/db/status?folder=ID`. Local byte match is `100 × inSyncBytes / globalBytes` with a positive denominator and consistent `needBytes` when supplied. Unknown, paused and error states have no meter. Pending items, deletions or receive-only changes suppress a full match. The deprecated `version` is a sequence number. `stateChanged` timestamps a transition.
- [Syncthing completion](https://docs.syncthing.net/rest/db-completion-get.html) uses `GET /rest/db/completion?folder=ID&device=ID` for one optional peer. Only `remoteState=valid` (field introduced in 1.20) allows peer counts and a percentage consistent with global and needed bytes. Empty folders and outstanding metadata or deletions with no needed bytes suppress the meter, including [Syncthing's synthetic 95%](https://github.com/syncthing/syncthing/blob/v1.29.5/lib/model/model.go#L858-L873). A blank local status prompts one local completion check without `device` (supported since 1.8). Only HTTP 404 with the exact trimmed [pause message](https://github.com/syncthing/syncthing/blob/v1.29.5/lib/model/model.go#L183) confirms a pause in this fallback. A local pause skips the peer read.
- rclone RC receives two sequential JSON POSTs with `{}`. The [`/core/stats`](https://rclone.org/rc/#core-stats) response covers all groups. The sizes of `transferring` and `checking` indicate current activity. Omitted arrays count as empty only with valid cumulative `bytes` and `errors`. The [`/job/list`](https://rclone.org/rc/#job-list) response includes finished calls in `jobids`. Count other active RC calls only when [`runningIds` (1.72+)](https://rclone.org/changelog/#v1-72-0-2025-11-21) includes the poll's [`x-rclone-jobid`](https://github.com/rclone/rclone/blob/v1.75.2/fs/rc/rcserver/rcserver.go#L300-L304), then exclude that ID. These process-wide readings provide no per-mount progress, speed or ETA.

### Loopback transport and lifecycle

`SyncRequest.cpp` drives [libcurl multi](https://curl.se/libcurl/c/curl_multi_socket_action.html) from Qt socket notifiers and a single-shot timer. Each feed allows one request at a time, 10 seconds between refresh starts, 8 seconds per cycle and 2 seconds per request. A cycle covers at most 32 distinct folder IDs (up to 96 Syncthing requests including fallback and peer reads) and two independent RC requests. Header and body callbacks cap each response at 16 KiB and 128 KiB respectively, including streamed bodies. Encoded content is rejected.

Only explicit ports on `http://127.0.0.1` are supported. Routes are fixed, proxies and redirects are disabled, and no existing provider config is read. The [Syncthing API key](https://docs.syncthing.net/dev/rest.html#api-key) and [RC credentials](https://rclone.org/rc/#security) travel in headers (`X-API-Key` and HTTP Basic). Trust the process listening on that port. HTTP is unencrypted and these credentials can grant control. HTTP 401/403 drops the session credential and marks the entire endpoint denied. Profile replacement, removal and shutdown destroy the corresponding feeds, requests and queued callbacks. Disabling `sync` drops both feeds' credentials and samples and removes the shared snapshot. Re-enabling or restarting requires fresh credentials.

### On-demand service diagnostics

`SystemdPage` captures the selected source row as a scoped `ServiceRef`. Each dialog owns its own `UnitDiagnostics` request from `SystemdServiceProvider`. Closing destroys the watchers. Refresh clears old text and starts a fresh request after completion. No scheduler, export or shared snapshot participates.

The request uses asynchronous Manager.GetUnit and individual Properties.Get calls with bus auto-start disabled. GetAll could return environment or command data. The root has 30 allowed properties. Each of at most 16 distinct neighbor names costs a lookup and at most four properties, for up to 111 calls. Systemd returns whole relation arrays. Only the first 16 names per relation are retained for round-robin selection. No recursive traversal occurs. Each call times out after 1.5 s and the whole request after 5 s. Error names and incomplete data remain visible. States can change between calls.

With `dbus-run-session` available, CTest runs `unit-diagnostics-tests` on a private session bus with a synthetic manager and a disconnected system bus. To exercise a desktop plugin directly, use e.g. `QT_QPA_PLATFORM=xcb LSD_PRIVATE_TEST_BUS=1 dbus-run-session -- build/unit-diagnostics-tests`. Keep the private bus wrapper in place.

### Storage explorer

`storage` is an on-demand module. `SystemCenter::storage` supplies one provider for the native page and publishes a narrow mount projection for search, favorites, overview and edge-triggered attention. The standard module checkbox gates new requests. Leaving the page stops its five-second timer, invalidates pending results, cancels the active worker and resets the I/O baseline. No SMART or mount action is involved.

- **Discovery.** One Qt Concurrent request reads bounded kernel metadata. It accepts at most 2 MiB of mountinfo, 8,192 records and 512 displayed filesystems. A delayed discovery expires after 10 seconds and keeps its slot until it returns. A boot-scoped SHA-256 digest of the mountinfo record distinguishes changed IDs, roots, targets, sources and options. Block aliases collapse by major/minor. A filesystem root is preferred over a subtree bind. Unsupported ancestors and stacked targets prevent measurement. A mountinfo digest does not prove physical locality or provide a permanent disk serial.
- **Worker.** The same executable starts in private `--storage-worker` mode before QApplication, without elevation. A single bounded request on stdin selects an opaque mount ID and supplies any relative path. Replies are framed on stdout. A fresh mount list, cache-only symlink-free `openat2`, descriptor `statx` mount/device checks and final inventory revalidation protect against replacement. The provider applies a 2.5 s deadline to capacity or history removal and 6.5 s to scans. It kills overdue work without synchronously waiting in the GUI and retains the slot until process exit. An uninterruptible kernel wait can prevent further work until the driver recovers.
- **Trends.** Available bytes use `f_bavail × f_frsize`. The difference from `f_bfree` is withheld space. Only fixed ext inode pools contribute inode warnings. Persistent history uses `capacity-v1.dat`, bounded binary records, nonblocking directory locking, owner checks and atomic replacement. Extended mount IDs strengthen the history key where available. Older kernels can recycle a legacy mount ID. A resize, clock discrepancy above two seconds, intervals outside 1–90 seconds or a step above 64 GiB/s breaks the rate window. Each interval must be positive and within a factor of three of the mean before projecting exhaustion. Historic points outside the window are displayed separately from the current rate.
- **I/O.** Up to 512 device rows from `/proc/diskstats` are bracketed by sysfs identity checks. Disk sequence numbers are used when available, with weaker inode identity on older kernels. Deltas use 512-byte sectors and monotonic intervals of 250 ms to 30 seconds. Suspend gaps, resets, replacement and missing identity suppress rates. Kernel I/O ticks approximate busy time. Weighted ticks divided by elapsed time estimate outstanding requests. Impossible percentages and unsupported timers are omitted. The PSI avg10 fields come from `/proc/pressure/io` independently of any device.
- **Investigation.** Descriptor-relative traversal uses `RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_XDEV` plus per-entry mount checks. Every name is pinned before descent. Ranking uses `stx_blocks × 512` and one inode set. Progress includes the current subtree. The optional deleted-open check shares the time budget, limits procfs iteration to 8,192 entries and checks mount IDs in fdinfo before and after permission-checked descriptor acquisition. It never reads process arguments or file contents. The previous result is used only for same-path, same-mount comparisons. Matching the root inode and each ranked name/inode pair avoids treating a new folder or a partial scan as a size delta. Inode reuse and changing hard-link traversal order can still affect comparisons. No scan results, paths or raw observations enter events or diagnostic export.

### Local inventories and launch

`SystemInventory` discovers XDG application IDs with user precedence, Hidden/NoDisplay masks, desktop visibility, TryExec and localized names/comments. Effective desktop entries are grouped by category. Native package inventories support Pacman, dpkg-query and RPM; Flatpak installation/ref identities remain distinct. Foreign Pacman packages are not assumed to be AUR.

Qt Concurrent performs bounded catalog/procfs/sysfs discovery outside the GUI thread. Metrics use CPU deltas, memory availability and available GPU counters; chart history is in-memory and bounded to 450 visible samples. Frequency sensor JSON values and their limits are normalized from Hz to MHz, consistent with the [upstream sensors frequency implementation](https://github.com/lm-sensors/lm-sensors/blob/master/prog/sensors/chips.c). Audio/node output and power metadata are projected through whitelists. VM views list VirtualBox registrations/running machines and QEMU process presence without reading process command lines or claiming guest health.

Catalog launches validate desktop paths and run `gio launch` asynchronously so errors are surfaced. A fixed allowlist opens specialist GUIs separately. No desktop Exec, profile, arbitrary user shell command or credentials are interpreted by the dashboard.

## Settings, events and diagnostics

Organization/application identity stays `LocalTools` / `Linux Service Dashboard`.

| Key family | Contract |
|---|---|
| `schema/version` | Additive schema version 2; future versions are not downgraded |
| `refresh/intervalSeconds` | Default 30, minimum 5 |
| `modules/<id>` | Default enabled; overview/settings remain available |
| `systemd/groups`, `systemd/group/*`, `activeGroup`, `watchedServices` | Preserve legacy groups/mirror; `systemd/showAll` distinguishes the all-services view |
| `mounts/*` | Existing saved profiles preserved |
| `storage/keepHistory` | Default false. Opt-in persistence applies only to subsequent Watch samples |
| `smart/*` | Existing schedule/history preserved |
| `theme/preference` | Stable `System`, `Light`, `Dark`, `OLED` values independent of translated labels |
| `ui/language` | `System`, `pl`, `en`; restart to apply |
| `favorites/ids` | Stable module/entity pairs |
| `notifications/enabled` | Default false; attention increases rate limited to one notification per minute |
| `panels/<hash>` | Validated user-approved panel address |
| `tables/*`, `centerTables/*` | Existing layouts and new tree header states; ignore automatic pre-data header changes |
| `backups/kopiaConfig` | Explicit path to an existing repository configuration; never copied into diagnostics |
| `sync/syncthing/{port,folders,device}`, `sync/rclone/port` | Opt-in ports and IDs only. Credentials and samples stay in memory |
| `centerTables/sync-v2` | Six-column synchronization layout. The legacy four-column layout remains untouched |

`EventStore` retains at most 1000 standardized records in application-local `events.json`, written atomically with owner-only file permissions. Records contain time/module/code, not command arguments, output or raw error text.

Diagnostic export is an explicit projection: app/Qt/kernel/platform version, generation time, schema version and module ID/enabled/tool availability/count/last-success/error flags. It never serializes records, QSettings values, logs, paths, account names, device identities or network addresses. Preview precedes saving; output is owner-readable/writable.

Incident evidence stays in the page model, outside shared snapshots, search, `EventStore` and QSettings. The general diagnostic report keeps its existing module fields. A separate `incident-timeline-v1` export in `IncidentReport.cpp` includes all groups from one read in boot order, regardless of table sorting or filtering. Its whitelist permits stable type codes, counts, exact Unix and monotonic endpoint timestamps in microseconds, read counters and a partial flag. Messages, sources, boot IDs, cursors and other identifying strings remain local. The preview and owner-only `QSaveFile` write use the same bytes.

## Theme and desktop integration

`MainWindow::applyTheme` delegates application palette and stylesheet generation to `ThemeManager` (`src/ui/ThemeManager.h/cpp`), retaining the initial system palette for `System` mode and providing high-contrast semantic status tones across `System`, `Light`, `Dark`, and `OLED`. `StatusBadgeDelegate` renders theme-aware status pills in table status columns. No page applies a private palette. The sidebar is grouped/collapsible and search navigates by identity.

`MainWindow` persists `window/geometry`, honors `window/closeToTray` and `window/startMinimizedToTray`, and connects `AlertMonitor` (`src/core/AlertMonitor.h/cpp`) for edge-triggered desktop notifications when `notifications/enabled` is active. `SmartProvider` and `SmartHelper` share device/transport validation rules via `src/helpers/SmartDeviceRules.h`, `SmartProvider` parses NVMe health logs alongside ATA attributes, `SmartHistoryDialog` provides CSV export and history clearing, `LogViewerDialog` supports `Ctrl+F` search/copy/save/monospace display, `SensorProvider` falls back to plain-text `sensors` output, `MountProfileStore` percent-encodes profile keys while stripping inline passwords, and `ServiceGroupSettings` supports deleting non-final groups.

Keep desktop id `io.github.Adiker.LinuxServiceDashboard` before showing windows. Runtime window/tray icons use embedded PNG resources via `serviceDashboardIcon()`; the tray attention badge starts with that same icon. Installed desktop and hicolor names stay unchanged. Qt chooses the compositor backend; code never forces QT_QPA_PLATFORM or layer-shell.

## Build, install and validation

CMake requires libcurl development files and Qt Core/Widgets/DBus/Concurrent/Test/Network/LinguistTools. `sync-provider` links libcurl. Qt Network supplies the test HTTP servers. `dashboard-core` is an object library shared by the application and UI tests. Translations are embedded in the executable. Build identity records version/revision and dirty state; source archives report an unknown revision unless the packager supplies the verified full commit ID through `-DLSD_SOURCE_REVISION=<sha>`. `--version` exits before QApplication.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

Repeat with Debug for release validation. Existing install rules place the binary, SMART helper, generated policy, desktop entry and icons under the selected prefix. `/usr/local` needs `LSD_INSTALL_POLKIT_POLICY_SYSTEM=ON` to put policy in the system actions directory. Test relocatable installs using DESTDIR before system installation; preserve the existing install/settings for rollback.

CTest targets:

- `StorageMountsTests`, `CapacityHistoryTests`, `StorageIoTests`, `StorageScanTests`, `StorageProviderTests` and `StorageUiTests` cover mount aliases, unsafe targets, rate validity, identity resets, allocation, cancellation, hidden-page races, sorted navigation, both languages and all themes. Its `fullDiskDuringSyncOutage` case uses a synthetic ENOSPC, a blocked discovery, a cancellable scan and a silent loopback endpoint. It exercises concurrent providers directly because navigating away from Storage intentionally cancels scans. The UI test supplies an isolated worker and exercises the real app entry point against a temporary history file. Run with `ctest --test-dir build -R 'Storage|Capacity' --output-on-failure`.
- `provider-parser-tests`: baseline parsing fixtures, plain-text `sensors` fallback, `SmartDeviceRules`, `MountProfileStore`, `ServiceGroupSettings::deleteGroup`, and edge-triggered `AlertMonitor`.
- `command-runner-tests`: missing programs, timeout, request coalescing and output bounds.
- `incident-timeline-tests` and `incident-report-tests` cover sender attribution, misleading text, malformed input, clock jumps, grouping, proximity and the export whitelist.
- `incident-provider-tests` uses a temporary executable to check limits, timeouts, cancellation, stale results, permissions, older output formats and event-loop responsiveness. `incident-ui-tests` exercises on-demand reads, filtering, navigation and preview with synthetic records, temporary settings, both languages and all themes.
- `incident-journal-smoke` builds a temporary two-boot journal using [systemd-journal-remote](https://www.freedesktop.org/software/systemd/man/latest/systemd-journal-remote.service.html) in file mode. Its wrapper directs the real `journalctl` exclusively to that file. The test skips if either tool is unavailable. Set `SYSTEMD_JOURNAL_REMOTE` to override the default executable path `/usr/lib/systemd/systemd-journal-remote`.
- `center-provider-tests`: scopes/unloaded units, Compose, schedules/outcomes, escaped names, XDG masks/localization, units and package projections.
- `firewall-provider-tests`: private DBus fixtures check denied/allowed inspection, exact sender identity, noninteractive authorization flags, request coalescing and nested port data.
- `smart-provider-tests`: controlled CLI responses cover health booleans, NVMe health logs, missing/null results, malformed JSON and USB attribute-only status. No hardware access or real authorization.
- `center-ui-tests`: temporary settings, migration/report privacy, evidence boundaries, sorted action identities, stable theme/language values, all pages in both languages and responsive asynchronous inventories. It does not execute destructive actions, launch real applications or run SMART checks.
- `sync-evidence-tests` checks missing, inconsistent, legacy and unknown fields and percentage boundaries.
- `sync-provider-tests` exercises loopback HTTP stubs, request limits, authentication, cancellation, stale rows and profile isolation.
- `sync-ui-tests` covers the EN/PL monitoring dialog, compact layouts, numeric sorting, mixed failures, shared identities and diagnostic privacy.

The first command measures one synthetic cycle. The optional live test requires Python 3, Syncthing and rclone on PATH.

```bash
build/sync-provider-tests boundedCycle
cmake --build build --target sync-probe
python3 tests/live_sync.py build/sync-probe
```

Five Release runs took 10–22 ms for 32 small loopback stub responses on Debian 13 with Qt 6.8.2. This excludes real indexing and rendering costs. The live fixture uses temporary authenticated instances, a disconnected peer identity and a local file copy. Syncthing 1.29.5 and 2.2.0 both returned 0% and 100% for different folders while the peer was disconnected. rclone 1.60.1-DEV exposed only legacy job IDs. With rclone 1.75.2, only the poll itself appeared in `runningIds` even during the copy.

To repeat the incident checks and inspect the full-page timing and event-loop tick count, run

```bash
ctest --test-dir build -R '^incident-' --output-on-failure
build/incident-provider-tests fullPageKeepsEventLoopResponsive
QT_QPA_PLATFORM=offscreen QT_SCALE_FACTOR=1.5 build/incident-ui-tests
```

Use offscreen/minimal startup checks and normal Wayland/XWayland sessions when available. UI test `LSD_CAPTURE_DIR` writes local review PNGs; `QT_SCALE_FACTOR` supports per-process scaling checks without changing desktop settings. Do not publish host-data screenshots without reviewing them.

## Limits

Structured task views require a systemctl version with JSON output; older versions report unavailable. Optional tools/permissions/daemons may limit data. Backup, synchronization and GPU configuration remain in their native tools. The dashboard does not verify repositories or manage cloud accounts. Raw command/tool output remains in its original language. Destructive operations are intentionally excluded from automated live-system tests.



## Distro packaging

- Arch Linux: `packaging/PKGBUILD` builds a system package with polkit policy in `/usr/share/polkit-1/actions`.
  Pin an immutable source commit before updating the recipe. Only the recipe should change after that commit. This keeps the archive checksum independent of the file that contains it. Verify the archive root and SHA-256 again on each update.
- Debian/RPM: CPack generators (`cpack -G DEB` / `cpack -G RPM`) are enabled in `CMakeLists.txt`.
