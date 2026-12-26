# 05 - Memory Bank Protocol

`memory-bank/` holds the durable, shared understanding of this project. It is the first
thing an agent reads and the last thing it updates.

## 1. Files and what belongs in each

| File | Content |
| --- | --- |
| `projectbrief.md` | What the project is, scope, hard constraints, non-goals |
| `productContext.md` | Why it exists, users, operating modes, build workflow |
| `systemPatterns.md` | Architecture, module boundaries, threading, data flow, cross-cutting patterns |
| `techContext.md` | Toolchain, presets, dependencies, output layout, build gotchas |
| `activeContext.md` | Current branch/HEAD, working-tree state, what we are working on right now |
| `progress.md` | What works, what is missing/risky, open questions, candidate next steps |

## 2. Reading order at the start of a session

1. `memory-bank/activeContext.md`
2. `memory-bank/projectbrief.md`
3. `memory-bank/systemPatterns.md` when the task touches architecture
4. `memory-bank/techContext.md` when the task touches the build

## 3. Rules for writing

- **Only verified facts.** Every claim must be traceable to a file, a CMake target, or a
  command you ran. Otherwise write `TBD / Not verified in repo`.
- **Keep it short.** Aim for 40-150 lines per file; replace stale text instead of appending
  to it.
- **ASCII only**, plain Markdown, level-2 headings (`##`).
- **No secrets, no credentials, no certificates.** Machine addresses such as
  `opc.tcp://192.168.1.10:4840` may be mentioned as configuration facts, not as defaults to
  copy around.
- **Date your entries** in `activeContext.md` and `progress.md` (ISO `YYYY-MM-DD`).

## 4. When to update

| Trigger | File |
| --- | --- |
| New module, target, thread, or data flow | `systemPatterns.md` |
| Build flag, preset, dependency, or output-path change | `techContext.md` |
| Scope, constraints, or non-goals change | `projectbrief.md` |
| User-visible behaviour or workflow change | `productContext.md` |
| Task finished / interrupted / direction changed | `activeContext.md` |
| Capability gained, gap found, risk discovered | `progress.md` |

Do not create additional top-level memory-bank files without asking. Sub-folders for
detailed design notes are acceptable if the index above stays accurate.
