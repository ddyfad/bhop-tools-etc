#!/usr/bin/env python3
"""Updates the SourceMod gamedata of a CS:S server, using https://offsets.bhop.tools

  python3 update_gamedata.py /path/to/server --from now    once, while everything works
  python3 update_gamedata.py /path/to/server               after every game update

Old files and a list of changes go to gamedata/changelog. Only certain values are written.
"""
import argparse, json, re, sys, time, urllib.request
from pathlib import Path

API = "https://offsets.bhop.tools/v2/css"
PLATFORMS = {"linux": "linux32", "linux64": "linux64", "windows": "win32", "windows64": "win64"}
CSS = ("css", "orangebox_valve", "cstrike")  # what SourceMod calls this engine and game
TOKEN = re.compile(r'"((?:\\[^\n]|[^"\\\n])*)"|//[^\n]*|;[^\n]*|/\*.*?\*/|([{}])|([^\s{}";]+)', re.S)


def read_entries(text):
    """The CS:S offsets and signatures of one gamedata file, and the names its "Addresses" use."""
    path, key, entries, addresses, skip = [], None, [], set(), False
    for token in TOKEN.finditer(text):
        quoted, brace, bare = token.groups()
        if brace == "{":
            path.append(key)
            key = None
            if len(path) == 2:
                skip = path[1] not in ("cstrike", "#default")
            elif len(path) == 3 and path[2] == "#supported":
                skip = True  # until it names CS:S
            elif len(path) == 4:
                entries.append({"game": path[1], "section": path[2], "name": path[3], "library": "server", "values": {}, "skip": skip})
        elif brace:
            if not path:
                raise ValueError("a } too many")
            path.pop()
        elif quoted is not None or bare:
            word = bare or quoted
            if key is None:
                key = word
                continue
            if path[2:] == ["#supported"] and word in CSS:
                skip = False
            elif len(path) > 3 and path[2] == "Addresses" and key == "signature":
                addresses.add(word)
            elif len(path) == 4 and key == "library":
                entries[-1]["library"] = word
            elif len(path) == 4 and key in PLATFORMS and quoted:
                entries[-1]["values"][key] = (word, *token.span(1))
            key = None
    if path:
        raise ValueError("a } is missing")
    return [e for e in entries if e["values"] and not e["skip"] and e["section"] in ("Offsets", "Signatures")], addresses


def is_used(file):
    """SourceMod's own folders have a list that says which of their files are for which game."""
    master = file.parent / "master.games.txt"
    if not master.is_file():
        return True
    block = re.search(r'"%s"\s*\{([^}]*)\}' % re.escape(file.name), master.read_text("latin-1"))
    return bool(block) and ('"' not in block[1] or any(f'"{word}"' in block[1] for word in CSS))


def fetch(url, body=None):
    request = urllib.request.Request(url, body and json.dumps(body).encode(), {"User-Agent": "update_gamedata"})
    for wait in (1, 5, None):
        try:
            with urllib.request.urlopen(request, timeout=60) as answer:
                return json.load(answer)
        except OSError as error:
            if wait is None:
                sys.exit(f"offsets.bhop.tools did not answer: {error}. Nothing was changed.")
            time.sleep(wait)


def installed_build(folder):
    for parent in [folder, *folder.parents]:
        manifest = parent / "steamapps/appmanifest_232330.acf"
        if manifest.is_file():
            return re.search(r'"buildid"\s+"(\d+)"', manifest.read_text(errors="replace"))[1]
    sys.exit("steamapps/appmanifest_232330.acf not found. Say which build the server has: --build NUMBER")


def main():
    args = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    args.add_argument("server", nargs="?", default=".", help="folder with cstrike in it, or a gamedata folder")
    args.add_argument("--from", dest="start", metavar="BUILD", help="the build these files last worked on, or now")
    args.add_argument("--build", help="the build to update to, or current; default: the installed one")
    args.add_argument("--dry-run", action="store_true", help="only show what would change")
    args.add_argument("--if-updated", action="store_true", help="stop at once if the game was not updated")
    args = args.parse_args()

    folder = Path(args.server).resolve()
    if (folder / "cstrike/addons/sourcemod/gamedata").is_dir():
        folder = folder / "cstrike/addons/sourcemod/gamedata"
    log = folder / "changelog"
    build = args.build or installed_build(folder)
    if build == "current":
        build = fetch(f"{API}/linux32/server/builds")["builds"][0]["buildId"]
    if args.if_updated and (log / "build.txt").is_file() and (log / "build.txt").read_text().strip() == build:
        return
    start = build if args.start == "now" else args.start

    # state.tsv remembers the build that each value is right for.
    state = {}
    if (log / "state.tsv").is_file():
        for line in (log / "state.tsv").read_text("latin-1").splitlines():
            *key, value, known = line.split("\t")
            state[tuple(key)] = (value, known)
    elif not start:
        sys.exit("First run: say which build your gamedata works on, --from now or --from NUMBER")

    files, asked, new_state = {}, [], {}
    for file in sorted(folder.rglob("*.txt"), key=lambda f: f.relative_to(folder).as_posix()):
        name = file.relative_to(folder).as_posix()
        if name.startswith("changelog/") or not is_used(file):
            continue
        text = file.read_bytes().decode("latin-1")
        try:
            entries, addresses = read_entries(text)
        except ValueError as error:
            print(f"SKIPPED {name}: {error}")
            continue
        files[name] = {"path": file, "text": text, "edits": []}
        for entry in entries:
            known = {}
            for platform, (value, *_) in entry["values"].items():
                key = (name, entry["game"], entry["section"], entry["name"], platform)
                old = state.get(key)
                known[platform] = old[1] if old and old[0] == value else start or ""
                new_state[key] = (value, known[platform])
            if set(known.values()) != {build} or args.start == "now":
                asked.append({**entry, "file": name, "known": known, "address": entry["name"] in addresses})

    changes, look = [], {}  # look: (value, why) -> platforms
    for at in range(0, len(asked), 100):
        part = asked[at:at + 100]
        items = []
        for number, entry in enumerate(part):
            item = {"id": str(number), "name": entry["name"], "old": {PLATFORMS[p]: v[0] for p, v in entry["values"].items()},
                    "from": {PLATFORMS[p]: b for p, b in entry["known"].items() if b}}
            if entry["section"] == "Signatures":
                item["module"] = entry["library"]
            items.append(item)
        for entry, result in zip(part, fetch(f"{API}/lookup", {"build": build, "items": items})["results"]):
            for platform, (value, first, last) in entry["values"].items():
                answer = result["platforms"][PLATFORMS[platform]] if "platforms" in result else {"result": "error", "evidence": result["error"]}
                if answer.get("reason") == "build_not_published":
                    sys.exit(f"Build {build} is not published yet. Nothing was changed, try again in a few minutes.")
                if answer.get("reason") == "dataset_unavailable":
                    sys.exit("offsets.bhop.tools has a problem right now. Nothing was changed, try again in a few minutes.")
                where = f'{entry["file"]}: {entry["name"]}'
                new = str(answer.get("value"))
                if answer.get("kind") == "symbol":
                    new = "@" + new
                fits = (answer.get("kind") in ("symbol", "signature")) == (entry["section"] == "Signatures")
                if answer["result"] != "found" or not fits:
                    why = answer.get("evidence") or answer.get("reason") or "not the kind of value this needs"
                    why = f'{answer["result"]}, {why}' + (f", maybe {new}" if answer.get("value") is not None and not answer.get("same") and new != value else "")
                    look.setdefault((where, why), []).append(platform)
                    continue
                # Without a yes or no the value works, but may fit other code too. Leave it if it works on this very build.
                if answer.get("same") is True or answer.get("same") is None and entry["known"][platform] == build:
                    new = value
                if new != value:
                    files[entry["file"]]["edits"].append((first, last, new))
                    changes.append(f"{where} ({platform}): {value} -> {new}")
                if answer.get("layoutChanged") and entry["address"]:
                    look.setdefault((where, "its code changed, check the numbers in \"Addresses\""), []).append(platform)
                new_state[entry["file"], entry["game"], entry["section"], entry["name"], platform] = (new, build)

    report = [f"Build {build}: {len(changes)} changed, {len(look)} to look at"]
    report += ["CHANGED " + line for line in changes] + [f"LOOK AT {where} ({', '.join(on)}): {why}" for (where, why), on in look.items()]
    print("\n".join(report))
    if args.dry_run:
        return
    log.mkdir(exist_ok=True)
    if changes:
        backup = log / f"{time.strftime('%Y%m%d-%H%M%S')}-{build}"
        backup.mkdir()
        (backup / "changes.txt").write_text("\n".join(report) + "\n", "latin-1", "replace")
        if state:
            (backup / "state.tsv").write_bytes((log / "state.tsv").read_bytes())
        for name, file in files.items():
            if file["edits"]:
                (backup / name).parent.mkdir(parents=True, exist_ok=True)
                (backup / name).write_bytes(file["text"].encode("latin-1"))
                text = file["text"]
                for first, last, new in sorted(file["edits"], reverse=True):
                    text = text[:first] + new + text[last:]
                file["path"].write_bytes(text.encode("latin-1"))
        print(f"Old files are in {backup}")
    (log / "state.tsv").write_bytes("".join("\t".join((*k, *v)) + "\n" for k, v in new_state.items()).encode("latin-1"))
    (log / "build.txt").write_text(build + "\n")


if __name__ == "__main__":
    main()
