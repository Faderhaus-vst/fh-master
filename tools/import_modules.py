# PB Master: die Modul-Plugins aus ihren Repos einbinden - läuft automatisch beim CMake-Konfigurieren.
#
#   python tools/import_modules.py --dest <build>/pbm/Modules      (macht CMakeLists.txt selbst)
#
# Master ist nur ein Bündel: die Module sind wortwörtlich die Plugins aus den Nachbarordnern ("D:\Claude Projekte\PB ...").
# Es gibt keine Kopien im Master-Repo. Das Skript erzeugt im Build-Ordner:
#   - je Modul den ganzen Quelltext aus Source/ (plus eingebundene Dateien außerhalb von Source/ unter ext/), jede Datei in
#     einen eigenen Namespace pbm_<id> gepackt (gleichnamige Klassen verschiedener Plugins kollidieren sonst)
#   - nur mechanische Anpassungen fürs Bündeln: createPluginFilter() -> pbm_<id>::createProcessor(),
#     pluginStrings() -> pbm_<id>::strings(), Kachelname m.<id> = NAME des Plugins ohne "PB", Wörterbuch-Schlüssel mit anderem Text als ein früherer -> "<id>.<schlüssel>"
#     (pb::tr ist global)
#   - sources.cmake (Quelldateien), depends.cmake (alle gelesenen Dateien und Ordner: ändert sich ein Plugin, konfiguriert
#     CMake beim nächsten Build neu), Embedded.h / EmbeddedStrings.h (Fabrik und Wörterbücher)
# Dateien werden nur geschrieben, wenn sich ihr Inhalt ändert (sonst baut MSBuild alles neu).
#
# Fehler (Abbruch, Build stoppt): Repo fehlt, eine der Anpassungen findet ihr Muster nicht mehr. Hinweis (kein Abbruch):
# Kit oder Designsystem eines Plugins weicht vom Stand in FH Master ab - gebaut wird gegen den Stand in FH Master.
import argparse, hashlib, os, re, sys

PROJECTS = os.environ.get("FH_MODULES_DIR", r"D:\Claude Projekte")
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

MODULES = [
    ("eq",    "PB EQ 2"),
    ("mb",    "PB Multiband"),
    ("sat",   "PB Saturation 2"),
    ("img",   "PB Stereo 2"),
    ("ts",    "PB Transient Shaper 2"),
    ("spec",  "PB Spectral"),
    ("max",   "PB Maximizer"),
    ("lim",   "PB Limiter 2"),
    ("vcomp", "PB Vintage Comp"),
    ("vlim",  "PB Vintage Limiter"),
    ("veq",   "PB Vintage EQ"),
    ("tape",  "PB Tape"),
    ("low",   "PB Low End"),
    ("bass",  "PB Bass Control"),
    ("stab",  "PB Stabilizer"),
    ("clar",  "PB Clarity"),
    ("match", "PB Match EQ"),
    ("unl",   "PB Unlimiter"),
    ("reb",   "PB Rebalance"),
    ("stem",  "PB Stem EQ"),
    # ab 2026-12: neue Module hinten anhängen (Typ-Index der älteren bleibt gleich)
    ("bass2", "PB Bass Control 2"),
    ("clip",  "PB Clipper 2"),
]

include_re = re.compile(r'^\s*#\s*include\s+"([^"]+)"')
processor_re = re.compile(r"^class\s+(\w+)\s*:\s*public\s+pb::Processor", re.M)
filter_re = re.compile(r"^[ \t]*(?:juce::)?AudioProcessor\s*\*\s*JUCE_CALLTYPE\s+createPluginFilter\s*\(\s*\).*$", re.M)   # nur die Definition, keine Erwähnung in Kommentaren
strings_re = re.compile(r"const\s+pb::i18n::Table&\s+pb::i18n::pluginStrings\s*\(\s*\)")
name_re = re.compile(r'^\s*NAME\s+"([^"]+)"', re.M)
entry_re = re.compile(r'\{\s*"([^"]+)"\s*,\s*"((?:[^"\\]|\\.)*)"\s*,\s*"((?:[^"\\]|\\.)*)"\s*\}')

errors, notes = [], []


def fail(msg):
    errors.append(msg)


def read(path):
    return open(path, encoding="utf-8-sig").read()


def closure(repo, files):
    """Alle per #include "..." erreichbaren Dateien des Repos (Kit-Header liegen nicht im Repo und fehlen hier)."""
    seen, todo = [], list(files)
    while todo:
        rel = todo.pop(0).replace("\\", "/")
        if rel in seen:
            continue
        path = os.path.join(repo, rel)
        if not os.path.exists(path):
            continue
        seen.append(rel)
        base = os.path.dirname(rel)
        for line in read(path).splitlines():
            m = include_re.match(line)
            if m:
                todo.append(os.path.normpath(os.path.join(base, m.group(1))).replace("\\", "/"))
    return seen


def all_sources(repo):
    out = []
    base = os.path.join(repo, "Source")
    for root, _, names in os.walk(base):
        for n in sorted(names):
            if n.endswith((".h", ".cpp")):
                out.append(os.path.relpath(os.path.join(root, n), repo).replace("\\", "/"))
    return out


def wrap(text, ns, origin):
    lines = text.splitlines()
    last_include, in_block = -1, False
    for i, line in enumerate(lines):
        s = line.strip()
        if in_block:
            in_block = "*/" not in s
            continue
        if s.startswith("/*"):
            in_block = "*/" not in s
            continue
        if s == "" or s.startswith("//") or s.startswith("#pragma"):
            continue
        if s.startswith("#include"):
            last_include = i
            continue
        break
    if any(l.strip().startswith("#include") for l in lines[last_include + 1:]):
        fail(f"{origin}: #include mitten in der Datei - kann nicht in einen Namespace gepackt werden")
    note = f"// Aus {origin} (erzeugt von tools/import_modules.py beim Konfigurieren), eingepackt in namespace {ns}."
    return "\n".join([note] + lines[: last_include + 1] + ["", f"namespace {ns} {{", ""] + lines[last_include + 1:]
                     + ["", f"}} // namespace {ns}", ""])


def bundle_transform(text, rel, mid):
    """Nur, was das Bündeln braucht - keine Änderung am Verhalten des Plugins."""
    name = os.path.basename(rel)
    if name == "Plugin.cpp":
        m = processor_re.search(text)
        if not m or not filter_re.search(text):
            fail(f"{mid}: Plugin.cpp ohne pb::Processor-Klasse oder createPluginFilter()")
            return text
        cls = m.group(1)
        text = filter_re.sub("std::unique_ptr<pb::Processor> createProcessor() { return std::make_unique<%s>(); }" % cls, text)
    if name == "Strings.cpp":
        if not strings_re.search(text):
            fail(f"{mid}: Strings.cpp ohne pb::i18n::pluginStrings()")
        text = strings_re.sub("const pb::i18n::Table& strings()", text)
        text = re.sub(r"(?<![\w:])Table\b", "pb::i18n::Table", text)
    return text


def tree_digest(folder):
    """Inhalt eines Ordners (Zeilenenden egal) - für den Vergleich Kit/Designsystem."""
    h = {}
    for root, _, names in os.walk(folder):
        for n in names:
            p = os.path.join(root, n)
            rel = os.path.relpath(p, folder).replace("\\", "/")
            data = open(p, "rb").read().replace(b"\r\n", b"\n")
            h[rel] = hashlib.sha1(data).hexdigest()
    return h


def check_shared(repo, folder, sub):
    mine, theirs = tree_digest(os.path.join(HERE, sub)), tree_digest(os.path.join(repo, sub))
    diff = sorted(k for k in set(mine) | set(theirs) if mine.get(k) != theirs.get(k))
    if diff:
        # nur ein Hinweis: gebaut wird gegen den Stand in FH Master (die Kit-Kopien der Plugins hinken oft hinterher)
        notes.append(f"{folder}: {sub}/ weicht von FH Master ab ({', '.join(diff[:4])}{' ...' if len(diff) > 4 else ''}) - "
                     f"gebaut wird mit dem Stand in FH Master")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dest", required=True)
    dest = os.path.abspath(ap.parse_args().dest)

    out = {}            # relativer Pfad unter dest -> Text
    depends = [os.path.abspath(__file__), os.path.join(HERE, "Source", "Strings.cpp")]
    sources, plugins, strings, names = [], [], [], []

    for mid, folder in MODULES:
        repo = os.path.join(PROJECTS, folder)
        if not os.path.isdir(os.path.join(repo, "Source")):
            fail(f"{folder}: Repo fehlt ({repo})")
            continue
        m = name_re.search(read(os.path.join(repo, "CMakeLists.txt")))
        if not m:
            fail(f"{folder}: kein NAME in pb_add_plugin (CMakeLists.txt)")
        else:
            n = m.group(1)
            names.append((mid, n[3:] if n.startswith(("PB ", "FH ")) else n))   # Kachelname = Plugin-Name ohne "FH"/"PB"
        check_shared(repo, folder, "kit")
        check_shared(repo, folder, "design")
        files = all_sources(repo)
        files += [f for f in closure(repo, files) if not f.startswith("Source/") and f not in files]
        depends += [os.path.join(repo, "CMakeLists.txt")]
        for root, dirs, _ in os.walk(os.path.join(repo, "Source")):
            depends.append(root)   # neue oder gelöschte Dateien ändern den Ordner
        for rel in files:
            src = os.path.join(repo, rel)
            depends.append(src)
            sub = rel[len("Source/"):] if rel.startswith("Source/") else "ext/" + rel
            text = bundle_transform(read(src), rel, mid)
            if "/" not in sub:
                text = re.sub(r'#include\s+"\.\./', '#include "ext/', text)
            key = mid + "/" + sub
            out[key] = wrap(text, "pbm_" + mid, f"{folder}/{rel}")
            if os.path.basename(sub) == "Strings.cpp":
                strings.append((mid, key))
            elif sub.endswith(".cpp"):
                (plugins if os.path.basename(sub) == "Plugin.cpp" else sources).append(key)

    # Gleicher Schlüssel, anderer Text: im späteren Modul umbenennen, damit jedes Plugin seine eigenen Texte behält
    seen = {}
    for k, en, de in entry_re.findall(read(os.path.join(HERE, "Source", "Strings.cpp"))):
        seen[k] = (en, de)
    for mid, key in strings:
        rename = []
        for k, en, de in entry_re.findall(out[key]):
            if k in seen and seen[k] != (en, de):
                rename.append(k)
            else:
                seen.setdefault(k, (en, de))
        if not rename:
            continue
        used = {k: 0 for k in rename}
        for path in [p for p in out if p.startswith(mid + "/")]:
            text = out[path]
            for k in rename:
                if not path.endswith("Strings.cpp"):
                    used[k] += text.count('"' + k + '"')
                text = text.replace('"' + k + '"', '"' + mid + "." + k + '"')
            out[path] = text
        unused = [k for k in rename if not used[k]]
        if unused:
            print(f"  Hinweis {mid}: {', '.join(unused)} im Code nicht wörtlich gefunden (nur im Wörterbuch oder zusammengesetzt)")

    if errors:
        print("FH Master - Module können nicht eingebunden werden:", file=sys.stderr)
        for e in errors:
            print("  " + e, file=sys.stderr)
        sys.exit(1)
    for n in notes:
        print("  Hinweis " + n)

    cm = lambda p: os.path.join(dest, p).replace("\\", "/")
    lines = ["# erzeugt von tools/import_modules.py", "set(PBM_MODULE_SOURCES"] + [f'    "{cm(s)}"' for s in sources]
    lines += [")", "set(PBM_EMBEDDED_SOURCES"] + [f'    "{cm(s)}"' for s in plugins]
    lines += [")", "set(PBM_MODULE_STRINGS"] + [f'    "{cm(k)}"' for _, k in strings] + [")", ""]
    out["sources.cmake"] = "\n".join(lines)
    out["depends.cmake"] = "\n".join(["# erzeugt von tools/import_modules.py: ändert sich etwas davon, konfiguriert CMake neu",
                                      "set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS"]
                                     + [f'    "{d}"'.replace("\\", "/") for d in sorted(set(depends))] + [")", ""])

    ids = [mid for mid, _ in strings]
    out["EmbeddedStrings.h"] = ("// erzeugt von tools/import_modules.py: Wörterbücher der eingebetteten Plugins\n#pragma once\n"
        "#include \"PbI18n.h\"\n\n" + "".join(f"namespace pbm_{m} {{ const pb::i18n::Table& strings(); }}\n" for m in ids)
        + "\nnamespace pbm\n{\n    /** Kachelnamen m.<id> = Name des Plugins (NAME in seiner CMakeLists.txt) ohne \"PB\". */\n"
        + "    inline const pb::i18n::Table& moduleNames()\n    {\n        static const pb::i18n::Table t {\n"
        + "".join(f'            {{ "m.{m}", "{n}", "{n}" }},\n' for m, n in names)
        + "        };\n        return t;\n    }\n\n"
        + "    inline std::vector<const pb::i18n::Table*> embeddedStrings()\n    {\n        return { "
        + ", ".join(f"&pbm_{m}::strings()" for m in ids) + ", &moduleNames() };\n    }\n}\n")
    out["Embedded.h"] = ("// erzeugt von tools/import_modules.py: eingebettete Plugins (Prozessor-Fabrik)\n#pragma once\n"
        "#include \"PbPlugin.h\"\n\n" + "".join(f"namespace pbm_{m} {{ std::unique_ptr<pb::Processor> createProcessor(); }}\n" for m in ids)
        + "\nnamespace pbm\n{\n    /** Fabrik eines eingebetteten Plugins. */\n"
        "    inline std::unique_ptr<pb::Processor> createEmbedded (const juce::String& id)\n    {\n"
        + "".join(f"        if (id == \"{m}\") return pbm_{m}::createProcessor();\n" for m in ids)
        + "        return {};\n    }\n}\n")

    # nur Geändertes schreiben, Verwaistes löschen
    written = 0
    for rel, text in out.items():
        path = os.path.join(dest, rel)
        if os.path.exists(path) and open(path, encoding="utf-8").read() == text:
            continue
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        written += 1
    wanted = {os.path.normcase(os.path.join(dest, r)) for r in out}
    for root, _, names in os.walk(dest):
        for n in names:
            p = os.path.join(root, n)
            if os.path.normcase(p) not in wanted:
                os.remove(p)
    print(f"FH Master: {len(MODULES)} Module eingebunden ({len(out)} Dateien, {written} neu geschrieben)")


main()
