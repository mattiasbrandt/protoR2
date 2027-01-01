#!/usr/bin/env python3
"""
PlatformIO pre-build script for protoR2astropixels (env:astropixels): embed
the dome's web in the firmware (ADR 0072 point 7).

Two sets, each under its own budget line in tools/build_budgets.json's
`astropixels` row, and the build fails when either is over:

  dome pages (embedded_pages_budget_bytes)
      astropixels/web/          served at /<name>
      astropixels/web/shared/   served at /shared/<name>
      data/update_flow.js       served at /update_flow.js, the one update
                                module the body's Firmware page uses too
      palette.css               generated: data/style.css's `:root` block and
                                nothing else, so the colors are protoR2's and
                                cannot drift from them
  body sections (body_sections_budget_bytes)
      astropixels/web/body/     served at /body/<path>: everything the body's
                                web loads from the dome
      astropixels/web/shared/   served at /body/shared/<name>

Each file is trimmed and minified the way the body's filesystem image is
(tools/web_text_stage.py, shared with tools/gzip_fsdata.py), gzipped by zopfli,
and written into one generated header, dome_pages_data.h, in $BUILD_DIR: a
`const` byte array per distinct file, which stays in flash and costs no RAM,
and the table astropixels/src/web/dome_pages.h declares. Nothing generated is
committed. A file both sets carry is stored once.

The modules under shared/ load in the order shared/load_order.txt lists, one
name a line; that order is what GET /api/identity reports as `shared`, so the
body's loader never needs editing when a module is added. Every .js there must
be listed, and every listed name must exist.

Each dome page is self-contained: data/style.css, data/web_api.js,
data/shell.js and data/_recovery_kernel.html are the body's, and none of them
is ever embedded.
"""

import json
import os
import re
import sys

Import("env")  # noqa: F821  (PlatformIO injects this)

# SCons runs this file with exec(), so the tools directory is found from the
# project, not from __file__ (the same as tools/gzip_fsdata.py).
PROJECT_DIR = env.subst("$PROJECT_DIR")  # noqa: F821
_TOOLS = os.path.join(PROJECT_DIR, "tools")
if _TOOLS not in sys.path:
    sys.path.insert(0, _TOOLS)
from web_text_stage import MINIFY_LOADERS, minify, stage_markup, zopfli  # noqa: E402

TAG = "embed_dome_pages"
ENV_NAME = "astropixels"
WEB = os.path.join(PROJECT_DIR, "astropixels", "web")
SHARED = os.path.join(WEB, "shared")
BODY = os.path.join(WEB, "body")
LOAD_ORDER = os.path.join(SHARED, "load_order.txt")
UPDATE_FLOW = os.path.join(PROJECT_DIR, "data", "update_flow.js")
STYLESHEET = os.path.join(PROJECT_DIR, "data", "style.css")
BUDGETS = os.path.join(PROJECT_DIR, "tools", "build_budgets.json")

CONTENT_TYPES = {
    ".html": "text/html",
    ".css": "text/css",
    ".js": "application/javascript",
    ".svg": "image/svg+xml",
}
# The body's, never the dome's (see the docstring).
NEVER_EMBEDDED = {"style.css", "web_api.js", "shell.js", "_recovery_kernel.html"}
ROOT_BLOCK_RE = re.compile(r"^:root\s*\{[^}]*\}", re.MULTILINE)


def fail(message):
    raise SystemExit("[%s] %s" % (TAG, message))


def palette_css():
    """data/style.css's `:root` block, the palette, as its own stylesheet."""
    with open(STYLESHEET, "r", encoding="utf-8") as fh:
        text = fh.read()
    match = ROOT_BLOCK_RE.search(text)
    if match is None:
        fail("%s has no top-level :root block to take the palette from." % STYLESHEET)
    return match.group(0) + "\n"


def files_in(directory, recursive):
    """Every file under directory, sorted, skipping dotfiles and load_order.txt."""
    found = []
    if not os.path.isdir(directory):
        return found
    for root, dirs, names in os.walk(directory):
        dirs[:] = sorted(d for d in dirs if not d.startswith("."))
        rel_root = os.path.relpath(root, directory)
        if not recursive and rel_root != ".":
            dirs[:] = []
            continue
        for name in sorted(names):
            if name.startswith(".") or os.path.join(root, name) == LOAD_ORDER:
                continue
            rel = name if rel_root == "." else os.path.join(rel_root, name)
            found.append((rel.replace(os.sep, "/"), os.path.join(root, name)))
        if not recursive:
            dirs[:] = []
    return found


def shared_load_order():
    """The shared modules' load order, checked against what shared/ holds."""
    listed = []
    if os.path.isfile(LOAD_ORDER):
        with open(LOAD_ORDER, "r", encoding="utf-8") as fh:
            listed = [line.strip() for line in fh if line.strip() and not line.startswith("#")]
    present = sorted(rel for rel, _ in files_in(SHARED, False) if rel.endswith(".js"))
    missing = [name for name in listed if name not in present]
    unlisted = [name for name in present if name not in listed]
    if missing or unlisted or len(set(listed)) != len(listed):
        fail(
            "%s must list every module in %s exactly once, in load order. Missing files: %s. "
            "Unlisted modules: %s." % (LOAD_ORDER, SHARED, ", ".join(missing) or "none",
                                        ", ".join(unlisted) or "none")
        )
    return listed


def staged_payload(name, path, text=None):
    """The file's bytes as the browser is sent them, before gzip."""
    base = os.path.basename(name)
    if base in NEVER_EMBEDDED:
        fail("%s is the body's %s; a dome page is self-contained and never embeds it." % (path, base))
    ext = os.path.splitext(base)[1].lower()
    if ext not in CONTENT_TYPES:
        fail("%s has no content type this script serves (%s)." % (path, ", ".join(sorted(CONTENT_TYPES))))
    if text is None:
        with open(path, "r", encoding="utf-8") as fh:
            text = fh.read()
    if ext == ".html":
        return stage_markup(path, text, TAG).encode("utf-8")
    if ext in MINIFY_LOADERS:
        return minify(path, text, TAG).encode("utf-8")
    return text.encode("utf-8")


def build_sets():
    dome = []  # (served path, source path, payload)
    for rel, path in files_in(WEB, False):
        dome.append(("/" + rel, path, staged_payload(rel, path)))
    shared = [(rel, path, staged_payload(rel, path)) for rel, path in files_in(SHARED, False)]
    dome += [("/shared/" + rel, path, payload) for rel, path, payload in shared]
    dome.append(("/update_flow.js", UPDATE_FLOW, staged_payload("update_flow.js", UPDATE_FLOW)))
    dome.append(("/palette.css", STYLESHEET + " :root", staged_payload("palette.css", STYLESHEET, palette_css())))

    body = [("/body/" + rel, path, staged_payload(rel, path)) for rel, path in files_in(BODY, True)]
    body += [("/body/shared/" + rel, path, payload) for rel, path, payload in shared]
    return dome, body


def budgets():
    with open(BUDGETS, "r", encoding="utf-8") as fh:
        row = json.load(fh).get("envs", {}).get(ENV_NAME)
    if row is None:
        fail("%s has no %s row." % (BUDGETS, ENV_NAME))
    try:
        return row["embedded_pages_budget_bytes"], row["body_sections_budget_bytes"]
    except KeyError as exc:
        fail("%s's %s row has no %s." % (BUDGETS, ENV_NAME, exc))


def compress(entries, cache):
    out = []
    for served, path, payload in entries:
        if payload not in cache:
            cache[payload] = zopfli(path, payload, TAG)
        out.append((served, cache[payload]))
    return out


def report(label, entries, budget):
    total = sum(len(data) for _, data in entries)
    print("[%s] %s: %d B gzipped of %d B" % (TAG, label, total, budget))
    for served, data in entries:
        print("[%s]   %7d B  %s" % (TAG, len(data), served))
    return total


def header_text(entries, shared_order):
    arrays = {}
    lines = [
        "// Generated by tools/embed_dome_pages.py on every build. Never committed.",
        "#pragma once",
        "",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
    ]
    for _, data in entries:
        if data in arrays:
            continue
        name = "kDomePageData%d" % len(arrays)
        arrays[data] = name
        body = ",".join("0x%02x" % b for b in data)
        lines.append("static const uint8_t %s[%d] = {%s};" % (name, len(data), body))
    lines.append("")
    lines.append("const DomePageEntry kDomePages[] = {")
    for served, data in entries:
        ctype = CONTENT_TYPES[os.path.splitext(served)[1].lower()]
        lines.append('    {"%s", "%s", %s, %d},' % (served, ctype, arrays[data], len(data)))
    lines.append("};")
    lines.append("const size_t kDomePageCount = sizeof(kDomePages) / sizeof(kDomePages[0]);")
    shared_json = json.dumps(shared_order, separators=(",", ":"))
    lines.append("const char kDomeSharedModulesJson[] = %s;" % json.dumps(shared_json))
    return "\n".join(lines) + "\n"


def main():
    order = shared_load_order()
    dome, body = build_sets()
    pages_budget, sections_budget = budgets()
    cache = {}
    dome_gz = compress(dome, cache)
    body_gz = compress(body, cache)
    dome_total = report("dome pages", dome_gz, pages_budget)
    body_total = report("body sections", body_gz, sections_budget)
    over = []
    if dome_total > pages_budget:
        over.append("the dome pages are %d B over embedded_pages_budget_bytes (%d B)"
                    % (dome_total - pages_budget, pages_budget))
    if body_total > sections_budget:
        over.append("the body sections are %d B over body_sections_budget_bytes (%d B)"
                    % (body_total - sections_budget, sections_budget))
    if over:
        fail("; ".join(over) + ". Trim the pages, or raise the line in %s with the measurement." % BUDGETS)

    out_dir = os.path.join(env.subst("$BUILD_DIR"), "dome_generated")  # noqa: F821
    os.makedirs(out_dir, exist_ok=True)
    out = os.path.join(out_dir, "dome_pages_data.h")
    text = header_text(dome_gz + body_gz, order)
    # Written only when it changed, so an unchanged web does not recompile the table.
    current = None
    if os.path.isfile(out):
        with open(out, "r", encoding="utf-8") as fh:
            current = fh.read()
    if current != text:
        with open(out, "w", encoding="utf-8") as fh:
            fh.write(text)
    # The two totals, for tools/check_build_budgets.py to report beside flash.
    with open(os.path.join(out_dir, "embedded_sizes.json"), "w", encoding="utf-8") as fh:
        json.dump({"dome_pages": dome_total, "body_sections": body_total}, fh)
    env.Append(CPPPATH=[out_dir])  # noqa: F821


main()
