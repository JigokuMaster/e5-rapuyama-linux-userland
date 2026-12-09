#!/usr/bin/env python3
"""Stage X-plore sources for a Linux build.

usage: stage.py <X-plore repo root> <stage dir>

Copies the needed source dirs into <stage dir>, then
  * rewrites #include lines so they resolve on a case-sensitive FS
    (backslashes -> '/', exact letter case),
  * applies the small, asserted source patches from patches.py.
The original tree is never modified.
"""
import os, re, shutil, sys

COPY = ["Include", "LibSrc", "LcgApps/src", "LcgApps/Explorer", "LcgApps/Lang"]
# include roots (relative to stage dir) used for resolving <...> / "..." includes
ROOTS = ["Include", "LibSrc/Common", "LibSrc/Common/UserInterface",
         "LibSrc/ImgLib/PNG", "LibSrc/ImgLib/JPG", "LcgApps/src", "LcgApps/src/Explorer"]
EXT = (".cpp", ".c", ".h")
INC = re.compile(r'^(\s*#\s*include\s*)([<"])([^>"]+)([>"])(.*)$')

STD = {"memory.h","string.h","math.h","stdio.h","stdlib.h","time.h","ctype.h","wchar.h","errno.h","setjmp.h","unistd.h","stdarg.h","limits.h","assert.h"}
_ls = {}
def listdir_ci(d):
    if d not in _ls:
        try: _ls[d] = {n.lower(): n for n in os.listdir(d)}
        except OSError: _ls[d] = {}
    return _ls[d]

def find_ci(base, rel):
    """case-insensitive lookup of rel (with '/') under base; returns exact rel or None"""
    cur, out = base, []
    for part in rel.split("/"):
        if part in ("", "."): continue
        if part == "..":
            out.append(".."); cur = os.path.dirname(cur); continue
        n = listdir_ci(cur).get(part.lower())
        if n is None: return None
        out.append(n); cur = os.path.join(cur, n)
    return "/".join(out) if os.path.isfile(cur) else None

def main():
    src, dst = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
    cwd = os.getcwd()
    def inside(a, b): return a == b or a.startswith(b.rstrip(os.sep) + os.sep)
    if dst == os.sep or inside(cwd, dst) or inside(src, dst):
        sys.exit("refusing to use %r as stage directory (it is, or contains, the current directory or the X-plore tree)" % dst)
    if os.path.exists(dst): shutil.rmtree(dst)
    os.makedirs(dst)
    for d in COPY:
        s = os.path.join(src, d)
        if not os.path.isdir(s):
            sys.exit("missing %s in %s (is this the X-plore repo root?)" % (d, src))
        shutil.copytree(s, os.path.join(dst, d), ignore=shutil.ignore_patterns("*.ncb", "*.vcproj", "*.psd"))
    fixed = unresolved = 0
    miss = {}
    for dp, _, fs in os.walk(dst):
        for f in fs:
            if not f.lower().endswith(EXT): continue
            p = os.path.join(dp, f)
            with open(p, "rb") as fh: raw = fh.read()
            text = raw.decode("latin-1")
            lines = text.split("\n"); changed = False
            for i, ln in enumerate(lines):
                m = INC.match(ln.rstrip("\r"))
                if not m: continue
                pre, o, tok, c, post = m.groups()
                t = tok.strip().replace("\\", "/")
                hit = None
                if t.lower() in ("zlib.h", "zlib/zlib.h", "zconf.h"):
                    # use the system zlib (-lz) instead of the 1990s copy in the repo
                    new = "%s<%s>%s" % (pre, "zlib.h" if "zlib" in t.lower() else "zconf.h", post)
                    cr = "\r" if ln.endswith("\r") else ""
                    if new + cr != ln: lines[i] = new + cr; changed = True; fixed += 1
                    continue
                if o == '"':
                    r = find_ci(dp, t)
                    if r: hit = r
                if hit is None:
                    for root in ROOTS:
                        r = find_ci(os.path.join(dst, root), t)
                        if r: hit = r; break
                if hit is None and t.lower() in STD:
                    hit = t.lower()
                if hit is None:
                    miss[tok] = miss.get(tok, 0) + 1; unresolved += 1; continue
                new = "%s%s%s%s%s" % (pre, o, hit, c, post)
                cr = "\r" if ln.endswith("\r") else ""
                if new + cr != ln: lines[i] = new + cr; changed = True; fixed += 1
            if changed:
                with open(p, "wb") as fh: fh.write("\n".join(lines).encode("latin-1"))
    # asserted patches
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import patches
    patches.apply(dst)
    # user overrides: anything in overlay/ (same relative layout as the X-plore tree) is copied
    # over the patched copy, so hand fixes survive a re-stage
    ov = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "overlay")
    if os.path.isdir(ov):
        for dp, dn, fs in os.walk(ov):
            for fn in fs:
                s = os.path.join(dp, fn)
                d = os.path.join(dst, os.path.relpath(s, ov))
                if not os.path.isdir(os.path.dirname(d)): os.makedirs(os.path.dirname(d))
                shutil.copyfile(s, d)
                print("overlay:", os.path.relpath(s, ov))
    print("stage: %d includes rewritten; %d non-local (system/platform) includes left alone" % (fixed, unresolved))
    if "-v" in sys.argv:
        for k, v in sorted(miss.items()): print("   ", k, v)

if __name__ == "__main__": main()
