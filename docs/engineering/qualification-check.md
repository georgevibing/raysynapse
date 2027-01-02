# Check a qualification run

Use this developer tool to check a [qualification](../qualification.md) record against a separately reviewed list of cases. The checker uses Node 24 and the local Git history. It runs no player and downloads nothing. The renderer and SDK do not use it.

## Run the check

Agree on the case list and limits before measuring. Save its SHA-256 digest and reviewer decision independently of the checkout and results. Retain the original and a reviewed diff for any amendment. From the repository root, set `$pin` to that trusted digest and `$candidate` to the full accepted commit ID. Use the actual paths to the matrix and run.

```powershell
node --test tools/qualification.test.mjs
node tools/qualification.mjs matrix.json --matrix-only --digest $pin
node tools/qualification.mjs matrix.json run/results.json --digest $pin --candidate $candidate --json
```

The first command exercises small synthetic records, including failed controls. The second checks just the matrix. The last checks every required trial and prints counts and the candidate. A failure exits nonzero and names the first problem on stderr. Preserve failed attempts. Restore the original input, retrieve any missing commits or evidence, or repeat the failed trial and review it again. A new candidate needs fresh final results.

## Specify the cases

Use UTF-8 JSON. Hash the exact bytes of each file. Use full lowercase hex for SHA-256 hashes and 40-character Git IDs. The [fixture](../../tools/qualification.test.mjs) shows a complete example.

- The matrix contains `version: 1`, `base` (original commit) and a nonempty `cases` array. Give each case a unique `id`, a `kind` of `final`, `transition` or `exercise`, and seven strings describing the run. These are `backend`, `configuration`, `workload`, `requested` and expected `active` technique, `control` and `input` (hash of the frozen input manifest). Include settings, fixed ticks and seed in the manifest.
- Specify the exact `adapter` for hardware checks. Set `review: true` for independent inspection and list any extra required file names in `artifacts`, such as `clip`. Optional `limits` map measured names to one or more numeric bounds, for example `{"seconds":{"min":1800},"error":{"max":1},"bytes":{"lt":1024}}`.
- A contractual exclusion needs an `exclusion` object naming the reviewed `rule` and a `controls` array with the IDs of all required final fallbacks and refusals for that same backend, adapter, configuration, workload, input and requested technique. Its active outcome must differ from the request. Supply a result for each control. To check a recovery, declare the ordered active states in `sequence` and provide the observed sequence in the raw record. Its last state must match `active`. Inspect the rule and coverage before pinning the matrix.
- For timing, give two final cases the same `timing` name with controls `baseline` and `candidate`. Match adapter, backend, configuration, workload, input and requested and active techniques. Record three alternating trials per side, numbered 1 to 3, with distinct start times. Other cases take trial 1 only. Every timing trial must meet the project budgets. Two paired increases in CPU or GPU p95 that each exceed the full spread of the three baseline readings fail the comparison. Inspect clocks and replay the comparison in reverse order. Set a minimum of zero on counts and absolute errors to reject negative placeholders.

## Record each trial

Results contain `version: 1`, `candidate` and a `records` array. Repeat the case ID and seven route fields using the actual observations. Include `trial`, tested `sha`, `status` (only `passed` satisfies a case), measured `adapter` for hardware, `command`, `operator`, UTC start time `at` ending in Z, and SHA-256 hashes `build` and `script`. The tested SHA is the candidate except for original timing controls and temporary transitions.

Each record's `artifacts` maps file names to objects containing a relative `path` inside the results directory and its `sha256`. All files must exist, contain data and match their hashes.

- `raw` is a JSON observation repeating the trial fields except `artifacts`. Include `software: false` for hardware, `reason` if the active path differs from the request and measured numbers under `metrics` for extra limits.
- Timing observations include `warmup` (at least 60 frames), paired arrays `cpuMs` (submission) and `gpuMs` (at least 360 measured frames each), and peak `payloadBytes`. The checker recomputes nearest-rank `cpuP95`, `cpuP99`, `gpuP95` and `gpuP99` and applies the [per-trial budgets](../qualification.md#the-shared-release-gate) plus any tighter matrix limits.
- For a transition, record the intermediate SHA. It must come after the original base. Attach `deletion` JSON with `id`, `sha`, deletion commit `removed`, `candidate`, the absence check's `command` and `absent: true`. Git must show that order from the original base.
- List the removed code in the deletion's `sites`, for example `[{"path":"raysynapse/old.cpp","text":"copies.submitted(ticket);"}]`. Give a path from the repository root with forward slashes and the exact text, with at least 12 visible characters. The checker reads the files from Git. The text must be in that file at the tested SHA and at the first parent of `removed`. It must be gone at `removed` and at the candidate. A deleted file counts as gone. An object that Git cannot read fails the check.
- List the handoffs in the transition's `raw` observation under `edges`. Include at least one with `direction: "old-to-new"` and one with `direction: "new-to-old"`. Each edge repeats the `path` and `text` of the removed site it crosses.
- For an exercise, include the contributor's `patch` file. Record its hash as `patch` in the raw observation along with the candidate `base`, `isolated: true` and `unchanged: true`.
- Transitions, exercises and any cases requesting review need a `review` JSON file. Supply `id`, `trial`, `sha`, `candidate`, the `raw` digest, a `hashes` map of every artifact except the review itself, a different `reviewer` from the operator, UTC review time `at`, `verdict: "passed"` and zero `open` findings.

The checker establishes consistency with the pinned matrix and measured bounds. It looks for removed text only in the named file, so reviewers check that the code was not moved or rewritten elsewhere. Reviewers still verify provenance, the legitimacy of exclusions, actual deletion and isolation, visual quality, stalls and regression against baseline noise.
