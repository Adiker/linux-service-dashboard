# System center delivery

The seven implementation increments are complete in the system-center PR series:

1. Identifiable builds, current baseline and documentation.
2. Grouped module navigation, shared snapshots, search, favorites and language infrastructure.
3. Scoped systemd services/tasks and Compose hierarchy/inventories.
4. Backup evidence, schedules, synchronization and cloud/local mounts.
5. Multi-source tunnel evidence, network/firewall/ports and shared local-server views.
6. Hardware/session metrics, XDG/native/Flatpak catalogs and VM/tool inventories.
7. Bounded events, diagnostic projection, notifications, full UI translations, palette/layout refinement and regression/platform validation.

Each PR targets main. Dependent increments include previous commits until preceding
PRs merge; inspect the increment commits for focused review. Preserve ancestry with
ordered merge commits, or update later branches against main when using squash merges.
No published history rewrite or branch deletion is needed.

## Native synchronization progress

The local monitoring increment adds opt-in, read-only progress for explicit Syncthing folders and an optional peer. The rclone RC view reports process-wide activity and counters. Both feed the shared synchronization page, search and pinned overview entries. A failed sample keeps its timestamp and loses its current meter. The module can be disabled independently.

Regression coverage includes authenticated loopback fixtures, bounded reads, cancellation, partial failures, diagnostics privacy, bilingual controls, numeric sorting and small-window layouts. The optional [live fixture](tests/live_sync.py) exercises isolated Syncthing and rclone processes. See [ARCHITECTURE.md](ARCHITECTURE.md) for compatibility and evidence limits.

Synchronization control, remote endpoints, a guarantee of mount completion, backup verification, advanced hardware configuration and remote monitoring remain outside this increment. Service presence alone still establishes neither transfer completion nor connectivity.
