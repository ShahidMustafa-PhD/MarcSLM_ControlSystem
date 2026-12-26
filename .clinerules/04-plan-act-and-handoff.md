# 04 - Plan/Act Discipline and Hand-off

## 1. Plan mode

When the user is in Plan mode, **do not modify any file and do not run state-changing
commands**. Investigate read-only and produce a plan:

- Restate the goal in one or two sentences.
- List the files you will touch and what changes in each.
- List the facts you verified in the repo, and the ones that are `TBD / Not verified in repo`.
- Call out safety impact and any build/verification steps you can run.
- Wait for approval before acting.

## 2. Act mode

1. **Snapshot first.** Run `git status --short` and note the pre-existing dirty files
   before your first edit. Never stage, revert, reformat or "clean up" a file that was
   already modified (this repo commonly has modified `CMakeLists.txt`,
   `controllers/processcontroller.*`, `controllers/scannercontroller.*`,
   `launcher/mainwindow.cpp`, `scanner/Scanner.cpp`).
2. **Read before writing.** Read the target file plus its callers/callees. Grep for the
   symbol you are changing; do not assume a header reflects the implementation.
3. **Keep the scope.** Change only what the task requires. No drive-by refactors, renames,
   reformatting, comment "fixes", dependency additions, or new files outside the task.
4. **Ask instead of guessing.** If a requirement is ambiguous or conflicts with a safety
   invariant, stop and ask - do not pick an interpretation silently.
5. **Verify.** Compile when possible; otherwise apply the checklist in
   `03-build-and-toolchain.md` section 5. Re-check `git status --short` at the end and
   confirm only your intended files changed.
6. **Never run** `git commit`, `git push`, `git reset --hard`, `git checkout -- <file>`,
   `git clean`, `git stash drop`, or force-push unless the user explicitly asked for that
   exact operation. Recommendations (such as `git rm --cached ...`) are output to the user
   as copy-paste text, not executed.

## 3. Hand-off format

Every task ends with a short summary containing:

- **What changed** - file-by-file, one line each.
- **Why** - the reason for each change.
- **Verification** - exactly what was run (build command and result, or "not built"
  with the reason) and what was checked by reading.
- **Safety note** - required when any safety-relevant code was touched.
- **Open items / TBD** - anything unverified, plus suggested follow-ups the user must
  approve (e.g. git commands, dependency installs).
- **Memory bank** - which `memory-bank/` files were updated, if any.

## 4. Things to refuse or escalate

- Requests to disable, bypass or weaken emergency stop, interlocks, watchdogs, position
  limits, or the laser arming sequence.
- Requests to commit secrets, credentials, certificates, or machine-specific paths
  (`opc.tcp://<ip>`, `C:/vcpkg/...`, `C:/Users/...`) into source.
- Requests to commit build output, binaries or generated data (`install/`, `build-*`,
  `Models/`, `DemoFiles/`, `*.marc`, `*.exe`, `*.dll`) - other than the vendor files in
  `RTC5 Files/` and `scanner/RTC5DLL.lib` that are intentionally tracked.
- Requests to edit `.vs/CopilotSnapshots/**` (stale copies, not source).
- Claims of test or build success that were not actually observed.
