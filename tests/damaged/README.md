# Damaged files

Files that are not valid SketchUp models, for testing that a failed import is handled well. They are kept out of `tests/models/` because they have no expected numbers.

| File | What it is | What OpenSKP 1.10.0 says |
| --- | --- | --- |
| `empty.skp` | 0 bytes | `Not a valid SketchUp file (bad header magic)` at stage `header` |
| `not_a_model.skp` | A line of text with a `.skp` name | `Not a valid SketchUp file (bad header magic)` at stage `header` |
| `cut_in_half.skp` | The first 360,001 bytes of `garden_studio.skp` (half of it) | A parse error at stage `legacy_walk` (C++: `legacy archive truncated`) |

For each of them the plugin must:

- show the library's message in the Message Log, with the file name;
- create no assets and no actors, and leave nothing half made in the Content Browser;
- keep the editor running.

The exact wording of the message is the library's and may change between versions; tests check that an error was reported, not its text.
