# nightly integration manifest

`nightly` is rebuilt, not appended to. Reset to `upstream/main`, merge the members below in this order with `--no-ff`, then commit this file last. This file exists only on `nightly`; drop it before any upstream-facing use.

The 2026-12-30 replay tracks 5 fork members (all current `origin` branches except `main` and `nightly`). All 5 merged cleanly with zero conflicts.

This replay starts from `upstream/main` at `f1a614449af2996c4ba33a54685dc494629218ba`.

| #  | Branch                                | PR | Owner        | Note  |
| -- | ------------------------------------- | -- | ------------ | ----- |
| 19 | `feat/scratchpad-drop-adopt`          | —  | `scratchpad` | clean |
| 21 | `fix/floating-drag-restore-animation` | —  | `drag`       | clean |
| 37 | `feat/launcher-process-handoff`       | —  | —            | clean |
| 45 | `fix/overview-floating-overhang-fade` | —  | `overview`   | clean |
| 53 | `feat/content-opacity`                | —  | `render`     | clean |

## Pinned inputs

- `feat/scratchpad-drop-adopt` at `a829ae6d44b4dcc0e5cc759f0183204e026a08d9`
- `fix/floating-drag-restore-animation` at `1a22d67f94a5f126b8e929c69fa6e533cc815ace`
- `feat/launcher-process-handoff` at `3ef35725d3a572c9396dc6b9ec9bfcf4b970c799`
- `fix/overview-floating-overhang-fade` at `98c45c466c08f9fbd473bca327cf1dd17e0b4173`
- `feat/content-opacity` at `7d7c554268291285ffcf8669e26f93afec3d491b`

## Conflicts

None — all 5 fork branches merged cleanly against `upstream/main` and against each other.

## Publication

The fork lease for this replay is `285e8c252fa7d261aab1444831d4405cfe73a905`.
