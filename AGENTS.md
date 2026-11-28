# Package source rules

Read the coding agreement in the BKPT workspace root (`../AGENTS.md` in
the standard checkout layout). For a worktree elsewhere, use the workspace
beside the primary checkout or the location in Eddie's personal instructions.

Keep the existing scaffold/component
index compatible with its current consumers. New firmware knowledge packs use
`knowledge/index.json`; they are not legacy scaffold packages.

Only BKPT-authored deliverables belong in new knowledge packages: package
definitions, source-backed claims/graphs, import maps, owned component code and
their provenance references. Do not add vendor PDFs, SDKs, headers, extracted
source/page dumps, generated SQLite databases, review transcripts or benchmark
outputs. Those are external inputs or installed artifacts, referenced by exact
hash and version. Preserve third-party notices already present in existing packages.

Reviewed input bytes and their attestations are immutable. Never normalize line
endings or rewrite source paths inside a reviewed graph without new review
bindings. Source presence, bounded review, implementation and hardware coverage
remain separate states. Pending C5 claims may be committed as explicitly
unqualified, excerpt-free projections. Their original evidence and review working
files stay external; projections must never inherit the review of original bytes.

This repository is public. Publish migration/research changes only within the
user-authorized scope, on a feature branch and draft PR. Do not merge them
into main as part of a Toolkit code PR. Root legacy index.json is unchanged by
the firmware knowledge migration.

## One graph per chip

A package manifest names its reviewed firmware target in `inputs.architecture`
and the matching review in `inputs.architecture_review`. In C5 these are under
`composed/`. C5's root `graph.json` holds the standalone packaged chip, and
`inputs.physical_boards` names the PCB definitions that join to it. Generate
these physical files with `knowledge/tools/physical_graph.py`. Legacy packages
keep the reviewed target at the root. No folder or file is named after a
review step or an iteration, and no older graph is kept in the tree: read one
from history with `git show <commit>:<path>` or by its blob. The layer the
generators start from is read that way too (`imports/device-inventory.json`
names its blob). Generate with the tools in `knowledge/tools`, write the
result with `package_graph.py`, and run the tool tests with
`BKPT_KNOWLEDGE_SOURCE_ROOT` set to the folder of the pinned sources. A source
the graph cites is never edited or renamed: a changed text is a new file.
`graph.review.json` binds the graph's bytes because the firmware tool's
catalog build asks for it.
Every capability carries a `brief` (graph schema 6), authored in
`imports/capability-briefs.json`; a capability is added together with its
brief, or the briefs stage refuses the graph.

## Recorder publication

Generate `viewalyzer-recorder/recorder` with `tools/sync_recorder.py` from the
committed ViewAlyzer release source; do not hand-edit vendored firmware. Keep
all advertised RTOS adapters, including nested assembly ports. New recorder
source directories must be classified explicitly so releases cannot omit them.
Run `python -B -m unittest tools.test_sync_recorder` and
`python -B tools/sync_recorder.py --source <ViewAlyzer> --check` before publishing.
The Suite release controller already runs this generator and its strict package
preflight before pushing; preserve compatibility with Suite's isolated rehearsal.
