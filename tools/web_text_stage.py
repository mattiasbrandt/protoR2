"""
Minify, gzip and trim web text for a firmware image: the steps the body's
LittleFS staging (tools/gzip_fsdata.py) and the dome firmware's embedded web
(tools/embed_dome_pages.py) share, so both images are built from the same
rules (ADR 0072).

No PlatformIO state: each caller passes its own tag for the error messages.
A missing tool, or an output that does not check out, fails the build with
SystemExit rather than staging a larger or broken image.
"""

import gzip
import os
import re
import shutil
import subprocess
import tempfile


# Minified before gzipping, by esbuild. HTML goes through stage_markup()
# instead; everything else is staged as written.
# esbuild parses the source, so it removes whitespace and comments without
# touching a string. rjsmin, the regex minifier tried first, rewrote the
# whitespace inside nested template literals in six files -- class="parts-row${`
# ${x}`}" lost its space and joined two class names -- and every file still
# passed `node --check`, so a syntax check is not evidence a minifier is safe.
#
# A .js file's local names are shortened too (--minify-identifiers), and its
# top-level names never are. These are classic scripts sharing globals: one
# file's top-level `function`, `const` or `var` is another's free reference,
# and esbuild, transforming a script rather than a module, leaves the top level
# as written for exactly that reason. A name inside a function is visible only
# there, so shortening it changes nothing another file or the page can see;
# esbuild never picks a short name that one of the file's own free references
# uses. --keep-names stays off: nothing in data/ reads a function's `.name`,
# and it would add two top-level `var` helpers and a call per function, which
# _member_parts() rightly refuses in a bundle member (#381). Inline <script>
# bodies in a page are not minified at all (stage_markup()).
MINIFY_LOADERS = {".js": "js", ".css": "css"}
# Shortens local names; on a script, never top-level ones (see above).
MINIFY_JS_ONLY_ARGS = ("--minify-identifiers",)



def minify(path, text, tag="gzip_fsdata"):
    """Return the file's text minified by esbuild. A missing or failing
    esbuild fails the build rather than quietly staging a larger image."""
    esbuild = shutil.which("esbuild")
    if esbuild is None:
        raise SystemExit(
            "[%s] cannot minify %s: esbuild is not on PATH. Install the "
            "esbuild package (pacman -S esbuild), or run `npm ci` and put "
            "node_modules/.bin on PATH." % (tag, path)
        )
    loader = MINIFY_LOADERS[os.path.splitext(path)[1].lower()]
    extra = list(MINIFY_JS_ONLY_ARGS) if loader == "js" else []
    result = subprocess.run(
        [esbuild, "--minify-whitespace", *extra, "--charset=utf8", "--log-level=warning",
         "--loader=%s" % loader],
        input=text,
        capture_output=True,
        text=True,
        encoding="utf-8",
    )
    if result.returncode != 0:
        raise SystemExit(
            "[%s] esbuild failed on %s (exit %d): %s"
            % (tag, path, result.returncode, result.stderr.strip())
        )
    return result.stdout


def zopfli(path, payload, tag="gzip_fsdata"):
    """Return `payload` gzipped by zopfli. A missing zopfli, or output that
    does not inflate back to `payload`, fails the build rather than quietly
    staging a larger or broken image.

    zopfli writes a stock gzip stream that any inflater reads, so nothing on
    the droid changes; it only searches harder than zlib -9 for a shorter
    encoding of the same bytes, and its header carries no timestamp, so the
    same input stages the same bytes. The CLI reads only a named file (not a
    pipe), and it exits 0 even when it could not open its input, so its exit
    code alone is not evidence: the round trip below is.
    """
    zopfli = shutil.which("zopfli")
    if zopfli is None:
        raise SystemExit(
            "[%s] cannot compress %s: zopfli is not on PATH. Install the "
            "zopfli package (pacman -S zopfli, or apt-get install zopfli)." % (tag, path)
        )
    with tempfile.TemporaryDirectory(prefix=tag + "-") as tmp:
        plain = os.path.join(tmp, "payload")
        with open(plain, "wb") as fh:
            fh.write(payload)
        result = subprocess.run([zopfli, "--gzip", "-c", plain], capture_output=True)
    if result.returncode != 0 or result.stderr.strip():
        raise SystemExit(
            "[%s] zopfli failed on %s (exit %d): %s"
            % (tag, path, result.returncode, result.stderr.decode("utf-8", "replace").strip())
        )
    try:
        roundtrip = gzip.decompress(result.stdout)
    except (OSError, EOFError) as exc:
        raise SystemExit("[%s] zopfli wrote no valid gzip stream for %s: %s" % (tag, path, exc))
    if roundtrip != payload:
        raise SystemExit(
            "[%s] zopfli's output for %s does not inflate back to its input." % (tag, path)
        )
    return result.stdout


# The elements whose content the HTML parser reads as text, not markup: a
# `<!--` inside one is part of the script, the style or the title, never a
# comment. Their bodies are copied verbatim; the only look inside one is the
# script-data check below, which refuses a body rather than change it.
RAW_TEXT_ELEMENTS = {
    "script", "style", "textarea", "title", "xmp", "iframe", "noembed", "noframes", "noscript",
}
# Markup inside a <pre> keeps its whitespace as written, so the trim skips it.
PRE_ELEMENT = "pre"
START_TAG_RE = re.compile(
    r"""<([A-Za-z][A-Za-z0-9-]*)(?:\s+[^\s"'>/=]+(?:\s*=\s*(?:"[^"]*"|'[^']*'|[^\s"'=<>`]+))?)*\s*(/?)>"""
)
END_TAG_RE = re.compile(r"</([A-Za-z][A-Za-z0-9-]*)\s*>")
DOCTYPE_RE = re.compile(r"<!DOCTYPE[^<>]*>", re.IGNORECASE)
# Script data that opens `<!--` and then names `<script` is "double escaped":
# the browser no longer ends the script at the next `</script>`, so where the
# block ends is not where a simple scan would put it.
SCRIPT_DOUBLE_ESCAPE_RE = re.compile(r"<!--[\s\S]*?<script[\s/>]", re.IGNORECASE)
WHITESPACE_ONLY_RE = re.compile(r"[ \t\n\r\f]+")


def stage_markup(path, text, tag="gzip_fsdata"):
    """Return an expanded page with its markup comments removed and the
    newline-bearing whitespace between tags cut to one newline.

    Runs after include expansion (gzip_fsdata.py's _expand_includes()), so
    every PA:INCLUDE directive is already replaced by its partial and none can
    be taken for a comment. The sources keep their comments: they document
    the pages and cost nothing once this runs.

    This is a scanner, not a whole-file regex, because a regex cannot tell a
    comment from a `<!--` inside a script string, a template literal, a title
    or a quoted attribute value. It is also not a full HTML tokenizer: it
    understands start tags with quoted attributes, end tags, the doctype,
    comments and the raw-text elements, and on anything else it fails the
    build rather than guess, the posture minify() takes. A page it refuses is
    rewritten into the shape it reads; the scanner is not widened to accept it.

    The trim keeps one newline rather than none: a whitespace node between two
    inline elements renders as a gap, and dropping it would close up buttons
    and pills written on separate lines. Text with any other character in it is
    left as written, as is everything inside a <pre> or a raw-text element.
    """
    def fail(at, why):
        raise SystemExit(
            "[%s] %s: %s at line %d of the expanded page. The comment "
            "stripper does not guess at markup it does not read; rewrite it."
            % (tag, path, why, text.count("\n", 0, at) + 1)
        )

    out = []
    pending = []  # text since the last tag, comments already dropped
    pre_depth = 0

    def flush():
        run = "".join(pending)
        del pending[:]
        if pre_depth == 0 and "\n" in run and WHITESPACE_ONLY_RE.fullmatch(run):
            run = "\n"
        out.append(run)

    i = 0
    n = len(text)
    while i < n:
        lt = text.find("<", i)
        if lt < 0:
            pending.append(text[i:])
            break
        pending.append(text[i:lt])
        if text.startswith("<!--", lt):
            # Searched from just past `<!`, so `<!-->` and `<!--->` end where
            # the browser ends them.
            end = text.find("-->", lt + 2)
            if end < 0:
                fail(lt, "an unterminated comment")
            if text.find("--!>", lt + 2, end + 3) >= 0:
                fail(lt, "a comment closed by '--!>'")
            i = end + 3
            continue
        if text.startswith("<!", lt):
            match = DOCTYPE_RE.match(text, lt)
            if match is None:
                fail(lt, "a '<!' that is neither a comment nor the doctype")
            flush()
            out.append(match.group(0))
            i = match.end()
            continue
        if text.startswith("</", lt):
            match = END_TAG_RE.match(text, lt)
            if match is None:
                fail(lt, "a '</' that is not an end tag")
            flush()
            out.append(match.group(0))
            if match.group(1).lower() == PRE_ELEMENT:
                pre_depth = max(0, pre_depth - 1)
            i = match.end()
            continue
        if text.startswith("<?", lt):
            fail(lt, "a '<?' processing instruction")
        if lt + 1 < n and text[lt + 1].isalpha():
            match = START_TAG_RE.match(text, lt)
            if match is None:
                fail(lt, "a '<' and a letter that is not a start tag")
            flush()
            out.append(match.group(0))
            i = match.end()
            name = match.group(1).lower()
            if name == "plaintext":
                # Everything after <plaintext> renders as text, to the end of the
                # document, so a `<!--` there is visible copy, not a comment.
                fail(lt, "a <plaintext>, after which the rest of the page is text")
            if name == PRE_ELEMENT:
                pre_depth += 1
            if name in RAW_TEXT_ELEMENTS:
                if match.group(2):
                    # HTML ignores the slash and reads on to a close tag; inside
                    # an <svg> it really is empty. Which one depends on where it
                    # sits, so it is refused rather than read either way.
                    fail(lt, "a self-closed <%s/>" % name)
                close = re.compile(r"</%s(?=[\s/>])[^>]*>" % name, re.IGNORECASE).search(text, i)
                if close is None:
                    fail(lt, "a <%s> with no closing tag" % name)
                body = text[i:close.start()]
                if name == "script" and SCRIPT_DOUBLE_ESCAPE_RE.search(body):
                    fail(lt, "a '<!--' followed by '<script' inside script data")
                out.append(body)
                out.append(close.group(0))
                i = close.end()
            continue
        # A '<' the parser reads as text: `a < b`, `<=`, a lone '<'.
        pending.append("<")
        i = lt + 1
    flush()
    return "".join(out)
