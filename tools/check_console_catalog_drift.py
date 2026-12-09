#!/usr/bin/env python3
"""Check that the committed Operation Catalog still matches the registry it came from.

docs/action-registry.yaml generates three committed files through
tools/generate_console_catalog.py - include/console_catalog.h,
src/console/console_catalog.cpp and data/console_help.txt - and the one failure
the generator cannot catch is nobody running it. A registry row edited with the
catalog left stale is a Console that answers for yesterday's registry, and a
hand-edited catalog is a Console that answers for no registry at all (#474).

    python3 tools/check_console_catalog_drift.py     # or: make check-console-catalog-drift

REPORT, NEVER REWRITE - the convention tools/check_action_registry_drift.py
set. It runs THE REAL GENERATOR, whose render functions build each file as a
string and write nothing, and byte-compares the result against the committed
files: a check that rebuilds what it tests in place can never fail twice. The
same shape as tools/check_droid_parts_drift.py, without that tool's write
interception, because this generator keeps its writes in main().

A row the generator refuses - a `console: excluded:` reason outside its fixed
list, or a `console: page:` that is not a page in SURFACES (data/shell.js) - is
reported here too, as the finding it is.

A display name, description or executor too long for the Console's help
reader is reported too: `help <op>` clamps each into a fixed buffer and answers
`<field>_truncated`, which the native suite catches only when it runs (#603,
#605). Each size is read from that buffer's declaration rather than copied
here, so the two cannot drift apart.

The slice gate carries this through tools/check_action_registry_drift.py, the
way that check carries check_wiring_cards_drift.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import generate_console_catalog as gen  # noqa: E402  (after the path insert above)


HELP_READER_PATH = gen.REPO_ROOT / "src" / "console" / "console_module.cpp"
# The locals consoleEmitHelpForOperation() clamps a row's prose fields into,
# keyed by the help file's field name: {field: the buffer's C name}.
HELP_BUFFERS = {"display_name": "displayName", "description": "description",
                "executor": "executor"}
HELP_BUFFER_RE = re.compile(r"\bchar\s+(" + "|".join(HELP_BUFFERS.values()) + r")\[(\d+)\]")


def rel(path: Path) -> str:
    return path.relative_to(gen.REPO_ROOT).as_posix()


def help_buffer_sizes(source: str) -> dict[str, int | None]:
    """Each help field's buffer in bytes, NUL included: {field: size}. A field
    is None unless `source` declares its buffer exactly once."""
    found: dict[str, list[int]] = {buffer: [] for buffer in HELP_BUFFERS.values()}
    for buffer, size in HELP_BUFFER_RE.findall(source):
        found[buffer].append(int(size))
    return {field: found[buffer][0] if len(found[buffer]) == 1 else None
            for field, buffer in HELP_BUFFERS.items()}


def check_help_field_lengths(entries, sizes: dict[str, int], errors: list[str]) -> None:
    """Append a finding for every help field the help reader would clamp.

    Measured as the help file writes the field - escaped, UTF-8 - because
    those are the bytes the reader copies (gen.help_prose_fields()). A
    display name or description naming `{output}` is composed with a board
    label first; those rows are short, and this does not model the label."""
    for entry in entries:
        for field, text in gen.help_prose_fields(entry).items():
            limit = sizes[field] - 1
            length = len(text.encode("utf-8"))
            if length > limit:
                errors.append(
                    f"{entry['name']}'s {field} is {length} bytes; `help` truncates past "
                    f"{limit} (char {HELP_BUFFERS[field]}[{sizes[field]}] in "
                    f"{rel(HELP_READER_PATH)}), so shorten it"
                )


def check(errors: list[str]) -> int:
    """Append every finding to `errors`; return how many files were compared."""
    try:
        outputs = gen.generate()
    except gen.CatalogError as error:
        errors.extend(f"{gen.GENERATOR_NAME} refuses {rel(gen.REGISTRY_PATH)}: {problem}"
                      for problem in error.problems)
        return 0

    for path, text in outputs.items():
        name = rel(path)
        if not path.exists():
            errors.append(f"{name} is missing; run {gen.GENERATOR_NAME}")
            continue
        # Bytes, so a re-encoding or a line ending changed under an editor is
        # drift rather than something a text read would normalise away.
        committed = path.read_bytes()
        built = text.encode("utf-8")
        if committed != built:
            errors.append(
                f"{name} is not what {gen.GENERATOR_NAME} produces from "
                f"{rel(gen.REGISTRY_PATH)} today ({len(committed)} bytes committed, "
                f"{len(built)} generated); regenerate it, never edit it by hand"
            )

    sizes = help_buffer_sizes(HELP_READER_PATH.read_text(encoding="utf-8"))
    lost = [HELP_BUFFERS[field] for field, size in sizes.items() if size is None]
    if lost:
        errors.extend(f"{rel(HELP_READER_PATH)} no longer declares exactly one "
                      f"`char {buffer}[N]`; teach this check where the help reader's "
                      "buffer went" for buffer in lost)
    else:
        check_help_field_lengths(gen.load_registry(gen.REGISTRY_PATH), sizes, errors)
    return len(outputs)


def main() -> int:
    errors: list[str] = []
    count = check(errors)
    if errors:
        print("Console catalog drift detected:", file=sys.stderr)
        for error in errors:
            print(f"  - {error}", file=sys.stderr)
        return 1
    print(f"Console catalog drift check passed ({count} committed files byte-identical "
          "to a fresh run).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
