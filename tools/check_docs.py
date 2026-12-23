"""Check relative links in the public guides, including exact GitHub filename case."""
from pathlib import Path
import re
import sys
from urllib.parse import unquote, urlsplit

ROOT = Path(__file__).resolve().parents[1]


def problems():
    pages = [ROOT / "CONTRIBUTING.md", ROOT / "licenses/README.md"]
    pages += [p for p in ROOT.iterdir() if p.name.lower() == "readme.md"]
    pages += [ROOT / "docs" / f"{name}.md" for name in ("BUILDING", "ARCHITECTURE", "PLAYING", "MAPS")]
    pages += sorted((ROOT / "mods").glob("*.md"))
    pages += sorted((ROOT / "mods").glob("*/*.md"))
    for page in pages:
        body = re.sub(r"^```.*?^```", "", page.read_text(encoding="utf-8"), flags=re.S | re.M)
        for href in re.findall(r'(?:\]\(|(?:src|href)=")([^\s")]+)', body):
            url = urlsplit(href)
            if url.scheme or url.netloc:
                continue
            target = (page.parent / unquote(url.path)).resolve() if url.path else page
            if not target.is_relative_to(ROOT) or not target.exists():
                yield page, href
                continue
            current = ROOT
            for part in target.relative_to(ROOT).parts:
                if part not in {p.name for p in current.iterdir()}:
                    yield page, href
                    break
                current /= part
            if url.fragment and target.suffix == ".md":
                titles = re.findall(r"^#+ (.+)$", target.read_text(encoding="utf-8"), re.M)
                if unquote(url.fragment) not in {re.sub(r"[^\w -]", "", t.lower()).replace(" ", "-") for t in titles}:
                    yield page, href


if __name__ == "__main__":
    errors = list(problems())
    for file, link in errors:
        print(f"{file.relative_to(ROOT)}: broken link: {link}", file=sys.stderr)
    sys.exit(bool(errors))
