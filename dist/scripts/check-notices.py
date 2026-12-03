#!/usr/bin/env python3
"""Checks the open source notices (resources/notices/notices.json) and the macOS app they ship in.

Usage:
  check-notices.py [--profile qt6|qt5] <Bom.app> [<notices.json>]
      Fails unless every library and plugin the app carries is listed by exactly one component
      of the notices of its build, and every file those notices list is in the app. The build
      is read from the app (Qt 5 frameworks are the legacy build) unless --profile names it.
  check-notices.py --manifest [<notices.json>]
      Checks the notices alone.

Either way the notices are checked first: each text is the file it names, byte for byte
(SHA-256), and the text of the licenses it says it is; each component has the texts of the
licenses it is used under and a source at its version; the plugin archives match the checksums
download-plugins.ps1 pins.

Exit status: 0 when everything is listed, 1 when something isn't (each problem is printed),
2 when an input is missing.
"""
import argparse
import hashlib
import json
import os
import re
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
DEFAULT_NOTICES = os.path.join(SCRIPT_DIR, "..", "..", "resources", "notices", "notices.json")
DEFAULT_DOWNLOADER = os.path.join(SCRIPT_DIR, "download-plugins.ps1")

# Words that only the text of each license has (any one of a list will do), so a text that says
# it is a license's has to be that license's
SIGNATURES = {
    "GPL-3.0": [["GNU GENERAL PUBLIC LICENSE", "Version 3, 29 June 2007"]],
    "GPL-2.0": [["GNU GENERAL PUBLIC LICENSE", "Version 2, June 1991"]],
    "LGPL-3.0": [["GNU LESSER GENERAL PUBLIC LICENSE", "Version 3, 29 June 2007"]],
    "LGPL-2.1": [["GNU LESSER GENERAL PUBLIC LICENSE", "Version 2.1, February 1999"]],
    "LGPL-2.0": [["GNU LIBRARY GENERAL PUBLIC LICENSE", "Version 2, June 1991"]],
    "Apache-2.0": [["Apache License", "Version 2.0, January 2004"]],
    "MPL-2.0": [["Mozilla Public License Version 2.0"]],
    "CC0-1.0": [["CC0 1.0 Universal"], ["Creative Commons", "CC0"]],
    "Unicode-3.0": [["UNICODE LICENSE V3"]],
    "Unicode-DFS-2016": [["UNICODE, INC. LICENSE AGREEMENT - DATA FILES AND SOFTWARE"]],
    "FTL": [["The FreeType Project LICENSE"]],
    "MIT": [["Permission is hereby granted", "WITHOUT WARRANTY"],
            ["Permission is hereby granted", "without warranty"],
            ["Permission is hereby granted, without written agreement"]],
    "MIT-open-group": [["Permission to use, copy, modify, distribute, and sell this software"]],
    "BSD-2-Clause": [["Redistribution and use in source and binary forms",
                      "Redistributions in binary form must reproduce"],
                     ["redistribution and use of this software (with or without changes)"]],
    "BSD-3-Clause": [["Redistribution and use in source and binary forms",
                      "Neither the name"],
                     ["Redistribution and use in source and binary forms",
                      "may be used to endorse or promote"]],
    "Zlib": [["This software is provided 'as-is'", "Altered source versions must be plainly"]],
    "IJG": [["Independent JPEG Group", "LEGAL ISSUES"],
            ["Independent JPEG Group", "Permission is hereby granted to use, copy, modify"]],
    "libpng-2.0": [["PNG Reference Library License version 2"]],
    "Libpng": [["COPYRIGHT NOTICE, DISCLAIMER, and LICENSE", "libpng versions 1.0.7"]],
    "libtiff": [["Permission to use, copy, modify, distribute, and sell this software",
                 "Sam Leffler"]],
    "LicenseRef-BSD-3-Clause-with-PCRE2-Binary-Like-Packages-Exception": [
        ["EXEMPTION FOR BINARY LIBRARY-LIKE PACKAGES"]],
    "LicenseRef-SHA1-Public-Domain": [["public domain implementation of the SHA-1"]],
    "LicenseRef-ICC-License": [["International Color Consortium"]],
    "LicenseRef-Google-Patents": [["Additional IP Rights Grant (Patents)"]],
    "LicenseRef-AOM-Patent-License-1.0": [["Alliance for Open Media Patent License 1.0"]],
    "LicenseRef-KDE-Accepted-LGPL": [["KDE e.V.", "GNU Lesser General Public License"]],
    "AFL-2.1": [["Academic Free License", "Version 2.1"]],
    "Imlib2": [["Imlib2"]],
    "X11": [["X Consortium"]],
    "HPND": [["Permission to use, copy, modify, and distribute this software and its"]],
    "HPND-sell-variant": [["Permission to use, copy, modify, distribute, and sell this software"]],
    "OFL-1.1": [["SIL OPEN FONT LICENSE", "Version 1.1"]],
}

# Licenses that ask for no text
NO_TEXT = {"LicenseRef-Public-Domain"}

MACHO_MAGICS = {b"\xfe\xed\xfa\xce", b"\xce\xfa\xed\xfe", b"\xfe\xed\xfa\xcf", b"\xcf\xfa\xed\xfe",
                b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca"}


def normalized(text):
    return " ".join(text.split()).lower()


def license_ids(expression):
    """The SPDX license ids in an expression, without their -only, -or-later or + suffixes."""
    ids = set()
    for token in re.split(r"[\s()]+", expression):
        if not token or token in ("AND", "OR", "WITH"):
            continue
        ids.add(re.sub(r"(-only|-or-later|\+)$", "", token))
    return ids


def pinned(origin):
    """Whether a text's origin names a fixed version: a tag or commit, not a branch."""
    if not origin.startswith("https://"):
        return False
    match = re.search(r"/(?:blob|raw|tree|\+)/([^/]+)/", origin)
    if not match:
        return False
    # A tag or commit has digits; Bom's own tag is this version's, filled in by the app
    ref = match.group(1)
    return ref not in ("master", "main", "HEAD", "trunk", "develop") and \
        re.search(r"\d|\{bomVersion\}", ref) is not None


def validate(notices, licenses_dir, downloader=None):
    problems = []
    profiles = notices.get("profiles", {})
    if not profiles:
        problems.append("The notices name no builds")
    for name, profile in profiles.items():
        for key in ("title", "sourceNote", "replacing", "plugins"):
            if not profile.get(key):
                problems.append("Build %s has no %s" % (name, key))
        for archive in profile.get("plugins", []):
            if not re.fullmatch(r"[0-9a-f]{64}", archive.get("sha256", "")):
                problems.append("Build %s: %s has no SHA-256" % (name, archive.get("name")))
            elif archive["sha256"] not in profile.get("sourceNote", ""):
                problems.append("Build %s: the source note doesn't give %s's SHA-256"
                                % (name, archive["name"]))

    texts = notices.get("texts", {})
    for key, text in texts.items():
        path = os.path.join(licenses_dir, text.get("file", ""))
        if not os.path.isfile(path):
            problems.append("Text %s: no file %s" % (key, text.get("file")))
            continue
        with open(path, "rb") as f:
            data = f.read()
        if hashlib.sha256(data).hexdigest() != text.get("sha256"):
            problems.append("Text %s: %s is not the file the notices name (SHA-256)"
                            % (key, text["file"]))
        content = normalized(data.decode("utf-8", errors="replace"))
        for spdx in text.get("spdx", []):
            options = SIGNATURES.get(spdx)
            if options is None:
                problems.append("Text %s: no signature for %s; add one to check-notices.py"
                                % (key, spdx))
            elif not any(all(normalized(words) in content for words in option)
                         for option in options):
                problems.append("Text %s: %s is not the text of %s" % (key, text["file"], spdx))
        origins = text.get("from", [])
        if not origins:
            problems.append("Text %s: no origin" % key)
        for origin in origins:
            if not pinned(origin):
                problems.append("Text %s: %s is not at a fixed version" % (key, origin))

    owners = {name: {} for name in profiles}
    used = set()
    for group in notices.get("groups", []):
        for component in group.get("components", []):
            name = component.get("name", "?")
            builds = component.get("builds", list(profiles))
            for build in builds:
                if build not in profiles:
                    problems.append("%s: no build %s" % (name, build))
            for key in component.get("texts", []):
                used.add(key)
                if key not in texts:
                    problems.append("%s: no text %s" % (name, key))
            expression = component.get("usedUnder") or component.get("license", "")
            needed = license_ids(expression) - NO_TEXT
            if not component.get("license"):
                problems.append("%s: no license" % name)
            given = set()
            for key in component.get("texts", []):
                given.update(texts.get(key, {}).get("spdx", []))
            for missing in sorted(needed - given):
                problems.append("%s %s: no text of %s" % (name, component.get("version", ""),
                                                          missing))
            version = component.get("version", "")
            source = component.get("source", "")
            if source and (not version or version.split(" ")[0] not in source):
                problems.append("%s: its source %s is not at version %s" % (name, source, version))
            for build in builds:
                for path in component.get("bundle", []):
                    if path in owners.get(build, {}):
                        problems.append("Build %s: %s is listed by %s and %s"
                                        % (build, path, owners[build][path], name))
                    owners.setdefault(build, {})[path] = name
    for key in sorted(set(texts) - used):
        problems.append("Text %s is not used" % key)

    # A component inside a file is inside one the build carries
    for group in notices.get("groups", []):
        for component in group.get("components", []):
            for build in component.get("builds", list(profiles)):
                for stem in component.get("inside", []):
                    if not any(path == stem or os.path.splitext(path)[0] == stem
                               for path in owners.get(build, {})):
                        problems.append("Build %s: %s is inside %s, which it doesn't list"
                                        % (build, component.get("name"), stem))

    if downloader:
        with open(downloader, encoding="utf-8") as f:
            pins = dict(re.findall(r"'([\w.-]+\.zip)'\s*=\s*'([0-9a-f]{64})'", f.read()))
        for name, profile in profiles.items():
            for archive in profile.get("plugins", []):
                if pins.get(archive.get("name")) != archive.get("sha256"):
                    problems.append("Build %s: download-plugins.ps1 pins %s to %s, the notices "
                                    "to %s" % (name, archive.get("name"),
                                               pins.get(archive.get("name")),
                                               archive.get("sha256")))
    return problems


def is_macho(path):
    try:
        with open(path, "rb") as f:
            return f.read(4) in MACHO_MAGICS
    except OSError:
        return False


def bundled_files(app):
    """The Mach-O files of the app's MacOS, Frameworks and PlugIns folders, relative to Contents.

    A file that links to another (a framework's Versions/Current/QtCore and QtCore) counts once,
    under the path that isn't a link; folders that link elsewhere (a framework copied as a link)
    are followed, links to folders inside them are not."""
    contents = os.path.join(app, "Contents")
    candidates = []
    for top in ("MacOS", "Frameworks", "PlugIns"):
        root = os.path.join(contents, top)
        if not os.path.isdir(root):
            continue
        for name in sorted(os.listdir(root)):
            start = os.path.join(root, name)
            if not os.path.isdir(start):
                candidates.append((start, top + "/" + name))
                continue
            real_start = os.path.realpath(start)
            for folder, dirs, files in os.walk(real_start):
                dirs[:] = sorted(d for d in dirs if not os.path.islink(os.path.join(folder, d)))
                relative = os.path.relpath(folder, real_start)
                for file in sorted(files):
                    shown = os.path.normpath(os.path.join(top, name, relative, file))
                    candidates.append((os.path.join(folder, file), shown))
    found = {}
    for path, shown in candidates:
        if not is_macho(path):
            continue
        real = os.path.realpath(path)
        # The path that isn't a link wins; then the shorter
        rank = (os.path.islink(path), len(shown), shown)
        if real not in found or rank < found[real][0]:
            found[real] = (rank, shown)
    return sorted(shown for rank, shown in found.values())


def app_profile(app):
    if os.path.isdir(os.path.join(app, "Contents", "Frameworks", "QtCore.framework",
                                  "Versions", "5")):
        return "qt5"
    return "qt6"


def check_app(notices, app, profile):
    if profile not in notices.get("profiles", {}):
        return ["The notices have no build %s" % profile]
    listed = {}
    for group in notices["groups"]:
        for component in group["components"]:
            if profile in component.get("builds", list(notices["profiles"])):
                for path in component.get("bundle", []):
                    listed[path] = component["name"]
    files = bundled_files(app)
    problems = ["Not in the open source notices of the %s build: %s" % (profile, path)
                for path in files if path not in listed]
    problems += ["In the open source notices of the %s build (%s) but not in the app: %s"
                 % (profile, listed[path], path) for path in sorted(listed) if path not in files]
    print("%d bundled files, %d listed for the %s build" % (len(files), len(listed), profile))
    return problems


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--profile", choices=("qt6", "qt5"))
    parser.add_argument("--manifest", action="store_true", help="check the notices alone")
    parser.add_argument("--downloader", default=DEFAULT_DOWNLOADER)
    parser.add_argument("paths", nargs="*")
    args = parser.parse_args(argv)

    paths = list(args.paths)
    app = None
    if not args.manifest:
        if not paths:
            parser.print_usage(sys.stderr)
            return 2
        app = paths.pop(0)
    notices_path = paths[0] if paths else DEFAULT_NOTICES
    if app is not None and not os.path.isdir(os.path.join(app, "Contents")):
        print("No app at %s" % app, file=sys.stderr)
        return 2
    if not os.path.isfile(notices_path):
        print("No notices at %s" % notices_path, file=sys.stderr)
        return 2
    if args.downloader and not os.path.isfile(args.downloader):
        print("No download-plugins.ps1 at %s" % args.downloader, file=sys.stderr)
        return 2
    with open(notices_path, encoding="utf-8") as f:
        notices = json.load(f)

    licenses_dir = os.path.join(os.path.dirname(notices_path), "licenses")
    problems = validate(notices, licenses_dir, args.downloader)
    if app is not None:
        profile = args.profile or app_profile(app)
        problems += check_app(notices, app, profile)
    for problem in problems:
        print(problem, file=sys.stderr)
    if problems:
        print("%d problems with the open source notices" % len(problems), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
