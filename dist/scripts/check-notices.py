#!/usr/bin/env python3
"""Checks the open source notices (resources/notices/notices.json) and the macOS app they ship in.

Usage:
  check-notices.py [--profile qt6|qt5] <Bom.app> [<notices.json>]
      Fails unless every library and plugin the app carries is listed by exactly one component
      of the notices of its build, and every file those notices list is in the app. The build
      is read from the app (Qt 5 frameworks are the legacy build) unless --profile names it.
  check-notices.py --manifest [<notices.json>]
      Checks the notices alone.

Either way the notices are checked first against the upstream facts, kept in one place
(dist/notices-upstream.json):
- each text is byte for byte the upstream file pinned there (SHA-256), from the address pinned
  there, and is the whole text of each license it says it is;
- each component's source and version are the ones pinned there for its build, and each
  component under the GPL or LGPL gives one;
- each macOS build is the one .github/workflows/build.yml makes (its Qt; every matrix row is
  read, plain or quoted, and a row that can't be read fails), and no other macOS build is made;
- its plugin archives are the ones download-plugins.ps1 names for that Qt, at the release and
  SHA-256 pinned in notices-upstream.json, the only place they are: the downloader must read
  them from there and download <release><archive name>, with no address or checksum of its own;
- each component has the texts of the licenses it is used under.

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
DEFAULT_UPSTREAM = os.path.join(SCRIPT_DIR, "..", "notices-upstream.json")
DEFAULT_DOWNLOADER = os.path.join(SCRIPT_DIR, "download-plugins.ps1")
DEFAULT_WORKFLOW = os.path.join(SCRIPT_DIR, "..", "..", ".github", "workflows", "build.yml")

# Words that only the text of each license has (all of one of the lists): for the long licenses
# their first and last parts, so a text that says it is a license's is that license's, whole
SIGNATURES = {
    "GPL-3.0": [["GNU GENERAL PUBLIC LICENSE", "Version 3, 29 June 2007",
                 "END OF TERMS AND CONDITIONS", "How to Apply These Terms to Your New Programs"]],
    "GPL-2.0": [["GNU GENERAL PUBLIC LICENSE", "Version 2, June 1991",
                 "END OF TERMS AND CONDITIONS", "How to Apply These Terms to Your New Programs"]],
    "LGPL-3.0": [["GNU LESSER GENERAL PUBLIC LICENSE", "Version 3, 29 June 2007",
                  "Revised Versions of the GNU Lesser General Public License"]],
    "LGPL-2.1": [["GNU LESSER GENERAL PUBLIC LICENSE", "Version 2.1, February 1999",
                  "END OF TERMS AND CONDITIONS", "How to Apply These Terms to Your New Libraries"]],
    "LGPL-2.0": [["GNU LIBRARY GENERAL PUBLIC LICENSE", "Version 2, June 1991",
                  "END OF TERMS AND CONDITIONS", "How to Apply These Terms to Your New Libraries"]],
    "Apache-2.0": [["Apache License", "Version 2.0, January 2004", "END OF TERMS AND CONDITIONS",
                    "APPENDIX: How to apply the Apache License"]],
    "MPL-2.0": [["Mozilla Public License Version 2.0",
                 "Exhibit B - \"Incompatible With Secondary Licenses\" Notice"]],
    "CC0-1.0": [["CC0 1.0 Universal", "Limitations and Disclaimers"],
                ["Creative Commons", "CC0", "Limitations and Disclaimers"]],
    "Unicode-3.0": [["UNICODE LICENSE V3"]],
    "Unicode-DFS-2016": [["UNICODE, INC. LICENSE AGREEMENT - DATA FILES AND SOFTWARE"]],
    "FTL": [["The FreeType Project LICENSE", "LEGAL TERMS"]],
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
    "OFL-1.1": [["SIL OPEN FONT LICENSE", "Version 1.1", "TERMINATION"]],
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


def copyleft(component):
    ids = license_ids(component.get("usedUnder") or component.get("license", ""))
    return any(i.startswith(("GPL", "LGPL")) for i in ids)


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


def version_key(version):
    return tuple(int(part) for part in version.split("."))


def expand(pattern, facts, version=""):
    """A pinned pattern with a build's facts in it; the app's own placeholders stay."""
    kde = facts.get("kde", "")
    values = {"kde": kde, "kdeSeries": ".".join(kde.split(".")[:2]), "version": version}
    for key, value in values.items():
        pattern = pattern.replace("{%s}" % key, value)
    return pattern


def check_texts(notices, upstream, licenses_dir):
    problems = []
    texts = notices.get("texts", {})
    pins = upstream.get("texts", {})
    for key, text in texts.items():
        file = text.get("file", "")
        path = os.path.join(licenses_dir, file)
        if not os.path.isfile(path):
            problems.append("Text %s: no file %s" % (key, file))
            continue
        with open(path, "rb") as f:
            data = f.read()
        pin = pins.get(file)
        if pin is None:
            problems.append("Text %s: %s has no upstream pin in notices-upstream.json"
                            % (key, file))
        else:
            if hashlib.sha256(data).hexdigest() != pin.get("sha256"):
                problems.append("Text %s: %s is not the upstream file pinned for it (its SHA-256 "
                                "differs from that of %s)" % (key, file, pin.get("url")))
            if text.get("from", [None])[0] != pin.get("url"):
                problems.append("Text %s: it says it is from %s, the pin says %s"
                                % (key, text.get("from", [None])[0], pin.get("url")))
        content = normalized(data.decode("utf-8", errors="replace"))
        for spdx in text.get("spdx", []):
            options = SIGNATURES.get(spdx)
            if options is None:
                problems.append("Text %s: no signature for %s; add one to check-notices.py"
                                % (key, spdx))
            elif not any(all(normalized(words) in content for words in option)
                         for option in options):
                problems.append("Text %s: %s is not the whole text of %s"
                                % (key, file, spdx))
        origins = text.get("from", [])
        if not origins:
            problems.append("Text %s: no origin" % key)
        for origin in origins:
            if not pinned(origin):
                problems.append("Text %s: %s is not at a fixed version" % (key, origin))
    named = {text.get("file") for text in texts.values()}
    for file in sorted(set(pins) - named):
        problems.append("notices-upstream.json pins %s, which no text names" % file)
    if os.path.isdir(licenses_dir):
        for file in sorted(set(os.listdir(licenses_dir)) - named):
            problems.append("%s is not a text of the notices" % file)
    return problems


SHA256 = re.compile(r"[0-9a-f]{64}")


def yaml_scalar(text):
    """A YAML scalar as a value: plain, 'single-quoted' or "double-quoted" (without escapes),
    with any comment after it; None when it is anything else (an alias, a list, a block)."""
    text = re.sub(r"\s+#.*$", "", text.strip())
    if len(text) >= 2 and text[0] == text[-1] == "'":
        inner = text[1:-1]
        if "'" in inner.replace("''", ""):
            return None
        return inner.replace("''", "'")
    if len(text) >= 2 and text[0] == text[-1] == '"':
        inner = text[1:-1]
        return None if '"' in inner or "\\" in inner else inner
    return text if re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", text) else None


def matrix_rows(workflow):
    """The rows of the workflow's matrix (include): each row's runner and Qt, and the problems with
    rows the check can't read (it fails closed on them)."""
    rows, problems = [], []
    lines = workflow.splitlines()
    for index, line in enumerate(lines):
        if re.match(r"\s*include:\s*$", line):
            indent = len(line) - len(line.lstrip())
            item = None
            for row in lines[index + 1:]:
                if not row.strip() or row.lstrip().startswith("#"):
                    continue
                if len(row) - len(row.lstrip()) <= indent:
                    break
                start = re.match(r"(\s*)- (.*)$", row)
                if start and (item is None or len(start.group(1)) == item["indent"]):
                    item = {"indent": len(start.group(1)), "lines": [start.group(2)]}
                    rows.append(item)
                elif item is not None:
                    item["lines"].append(row.strip())
    parsed = []
    runners_seen = 0
    for item in rows:
        values = {}
        for line in item["lines"]:
            pair = re.match(r"([A-Za-z_][\w-]*):(.*)$", line)
            if not pair:
                problems.append("build.yml has a matrix row line check-notices.py can't read: %s"
                                % line)
                continue
            values[pair.group(1)] = pair.group(2)
        if "runner" not in values:
            problems.append("build.yml has a matrix row without a runner: %s"
                            % "; ".join(item["lines"]))
            continue
        runners_seen += 1
        runner = yaml_scalar(values["runner"])
        qt = yaml_scalar(values["qtVersion"]) if "qtVersion" in values else None
        if runner is None or ("qtVersion" in values and qt is None):
            problems.append("build.yml has a matrix row check-notices.py can't read: %s"
                            % "; ".join(item["lines"]))
            continue
        parsed.append((runner, qt))
    # Every runner the workflow names is in a row read above
    if len(re.findall(r"^\s*(?:- )?runner\s*:", workflow, re.M)) != runners_seen:
        problems.append("build.yml names a runner outside the matrix rows check-notices.py reads")
    if not parsed:
        problems.append("build.yml has no matrix rows check-notices.py can read")
    return parsed, problems


def check_downloader(downloader):
    """The downloader takes the release and the archives' checksums from the pins and nothing
    else: no release address or checksum of its own, and the address it downloads built from
    the pinned release."""
    problems = []
    for needed, what in ((r"notices-upstream\.json", "read dist/notices-upstream.json"),
                         (r"ConvertFrom-Json", "parse it"),
                         (r"\$release\s*=\s*\$upstream\.plugins\.release\b",
                          "take the release from its plugins.release"),
                         (r"\$pinnedArchives\s*=\s*\$upstream\.plugins\.archives\b",
                          "take the archives from its plugins.archives"),
                         (r"\$downloadUrl\s*=\s*\"\$release\$artifactName\"",
                          "download <release><archive name>"),
                         (r"Invoke-WebRequest\s+-URI\s+\$downloadUrl\b",
                          "download that address")):
        if not re.search(needed, downloader):
            problems.append("download-plugins.ps1 doesn't %s" % what)
    if len(re.findall(r"Invoke-WebRequest", downloader)) != 1:
        problems.append("download-plugins.ps1 downloads in more than one place")
    if len(re.findall(r"\$downloadUrl\s*=", downloader)) != 1:
        problems.append("download-plugins.ps1 sets the download address in more than one place")
    for literal in re.findall(r"https?://[^\s\"'`]+", downloader):
        problems.append("download-plugins.ps1 has an address of its own: %s" % literal)
    if re.search(r"releases/download|kimageformats-binaries/releases", downloader):
        problems.append("download-plugins.ps1 names a kimageformats-binaries release itself")
    for literal in SHA256.findall(downloader):
        problems.append("download-plugins.ps1 has a checksum of its own: %s" % literal)
    return problems


def check_case(value, path="notices-upstream.json"):
    """PowerShell's ConvertFrom-Json refuses keys that differ only by case."""
    problems = []
    if isinstance(value, dict):
        seen = {}
        for key in value:
            if key.lower() in seen:
                problems.append("%s has the keys %s and %s, which differ only by case"
                                % (path, seen[key.lower()], key))
            seen[key.lower()] = key
        for key, item in value.items():
            problems += check_case(item, path + "/" + key)
    elif isinstance(value, list):
        for item in value:
            problems += check_case(item, path)
    return problems


def check_builds(notices, upstream, downloader, workflow):
    """Each macOS build is the one the workflow makes, with the archives the downloader takes,
    from the release and at the checksums the facts pin."""
    problems = check_downloader(downloader) + check_case(upstream)
    profiles = notices.get("profiles", {})
    facts_plugins = upstream.get("plugins", {})
    release = facts_plugins.get("release", "")
    commit = facts_plugins.get("commit", "")
    archives_pinned = facts_plugins.get("archives", {})
    if not re.fullmatch(r"https://\S+/", release):
        problems.append("notices-upstream.json pins no plugin release address")
    if not archives_pinned:
        problems.append("notices-upstream.json pins no plugin archives")
    for archive, sha256 in archives_pinned.items():
        if not re.fullmatch(r"[\w.-]+\.zip", archive):
            problems.append("notices-upstream.json pins an archive named %r" % archive)
        if not isinstance(sha256, str) or not SHA256.fullmatch(sha256):
            problems.append("notices-upstream.json pins %s to %r, not a SHA-256"
                            % (archive, sha256))

    # The workflow's matrix: every macOS row must be one of the pinned builds, and each pinned
    # build one row
    rows, row_problems = matrix_rows(workflow)
    problems += row_problems
    mac_rows = [row for row in rows if row[0].startswith("macos")]
    builds = upstream.get("builds", {})
    pinned_rows = {(facts.get("runner"), facts.get("qt")) for facts in builds.values()}
    for runner, qt in mac_rows:
        if (runner, qt) not in pinned_rows:
            problems.append("build.yml builds on %s with Qt %s, which notices-upstream.json "
                            "doesn't pin" % (runner, qt))

    # Which archives the downloader takes for a Qt
    names = re.search(r"\$pluginNames\s*=\s*(.+)", downloader)
    plugins = re.findall(r'"([\w-]+)"', names.group(1)) if names else []
    rule = re.search(r"\$qtVersion -lt \[version\]'([\d.]+)' \? \"([^\"]+)\" : \"([^\"]+)\"",
                     downloader)
    if not plugins or not rule:
        problems.append("download-plugins.ps1 no longer names its plugins and macOS images as "
                        "check-notices.py reads them")
        return problems

    # The codecs' sources are pinned by the vcpkg revision the plugin build used
    for name, pin in upstream.get("sources", {}).items():
        by = pin.get("pinnedBy")
        if by and "/%s/ports/" % facts_plugins.get("vcpkg") not in by:
            problems.append("%s is pinned by %s, not by vcpkg at %s"
                            % (name, by, facts_plugins.get("vcpkg")))

    for name, profile in profiles.items():
        if profile.get("inventory", True) and name not in builds:
            problems.append("Build %s is not in notices-upstream.json" % name)
    for name, facts in builds.items():
        profile = profiles.get(name)
        if profile is None:
            problems.append("notices-upstream.json has build %s, the notices don't" % name)
            continue
        qt = facts.get("qt", "")
        made = [row_qt for runner, row_qt in mac_rows if runner == facts.get("runner")]
        if made != [qt]:
            problems.append("Build %s: build.yml builds on %s with Qt %s, the pins say %s"
                            % (name, facts.get("runner"),
                               ", ".join(map(str, made)) or "nothing", qt))
        if profile.get("qt") != qt or "Qt %s" % qt not in profile.get("title", ""):
            problems.append("Build %s: its Qt and title don't name Qt %s" % (name, qt))
        image = rule.group(2) if version_key(qt) < version_key(rule.group(1)) else rule.group(3)
        expected = {"%s-%s-%s.zip" % (plugin, image, qt) for plugin in plugins}
        archives = {archive.get("name"): archive.get("sha256")
                    for archive in profile.get("plugins", [])}
        if set(archives) != expected:
            problems.append("Build %s: the notices name the archives %s, download-plugins.ps1 "
                            "takes %s" % (name, sorted(archives), sorted(expected)))
        note = profile.get("sourceNote", "")
        for revision in (commit, facts_plugins.get("vcpkg", ""), facts_plugins.get("qtapng", "")):
            if not revision or revision[:7] not in note:
                problems.append("Build %s: the source note doesn't name revision %s"
                                % (name, revision))
        for archive, sha256 in archives.items():
            if not SHA256.fullmatch(sha256 or ""):
                problems.append("Build %s: the notices give %s no SHA-256" % (name, archive))
                continue
            if archives_pinned.get(archive) != sha256:
                problems.append("Build %s: notices-upstream.json pins %s to %s, the notices to %s"
                                % (name, archive, archives_pinned.get(archive), sha256))
            if release + archive not in note or sha256 not in note:
                problems.append("Build %s: the source note doesn't give %s's address and SHA-256"
                                % (name, archive))
    return problems


def check_components(notices, upstream):
    problems = []
    profiles = notices.get("profiles", {})
    texts = notices.get("texts", {})
    sources = upstream.get("sources", {})
    builds_facts = upstream.get("builds", {})
    owners = {name: {} for name in profiles}
    used = set()
    for group in notices.get("groups", []):
        for component in group.get("components", []):
            name = component.get("name", "?")
            builds = component.get("builds")
            if not builds:
                problems.append("%s: no builds" % name)
                builds = []
            for build in builds:
                if build not in profiles:
                    problems.append("%s: no build %s" % (name, build))
            for key in component.get("texts", []):
                used.add(key)
                if key not in texts:
                    problems.append("%s: no text %s" % (name, key))
            if not component.get("license"):
                problems.append("%s: no license" % name)
            needed = license_ids(component.get("usedUnder") or component.get("license", ""))
            given = set()
            for key in component.get("texts", []):
                given.update(texts.get(key, {}).get("spdx", []))
            for missing in sorted(needed - NO_TEXT - given):
                problems.append("%s %s: no text of %s" % (name, component.get("version", ""),
                                                          missing))

            # Its source and version are the pinned ones, for each build
            pin = sources.get(name)
            for build in builds:
                facts = builds_facts.get(build, {})
                if component.get("source"):
                    if not pin or "url" not in pin:
                        problems.append("%s: its source %s is not pinned in "
                                        "notices-upstream.json" % (name, component["source"]))
                        break
                    version = expand(pin["version"], facts)
                    url = expand(pin["url"], facts, version)
                    if component.get("version") != version:
                        problems.append("%s (%s build): version %s, pinned %s"
                                        % (name, build, component.get("version"), version))
                    if component["source"] != url:
                        problems.append("%s (%s build): its source %s is not the pinned %s"
                                        % (name, build, component["source"], url))
                elif copyleft(component) and not (pin and pin.get("partOf")):
                    problems.append("%s: under %s but gives no source"
                                    % (name, component.get("usedUnder")
                                       or component.get("license")))
                    break

            # The files of the builds that list them (the macOS ones), one owner each
            for build in builds:
                if not profiles.get(build, {}).get("inventory", True):
                    continue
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
            for build in component.get("builds", []):
                if not profiles.get(build, {}).get("inventory", True):
                    continue
                for stem in component.get("inside", []):
                    if not any(path == stem or os.path.splitext(path)[0] == stem
                               for path in owners.get(build, {})):
                        problems.append("Build %s: %s is inside %s, which it doesn't list"
                                        % (build, component.get("name"), stem))
    return problems


def check_profiles(notices):
    problems = []
    profiles = notices.get("profiles", {})
    if not profiles:
        problems.append("The notices name no builds")
    for name, profile in profiles.items():
        inventory = profile.get("inventory", True)
        keys = ("title", "intro", "sourceNote") + (("replacing", "plugins") if inventory else ())
        for key in keys:
            if not profile.get(key):
                problems.append("Build %s has no %s" % (name, key))
        replacing = " ".join(profile.get("replacing", []))
        if inventory and ("Bom.app" in replacing or "{appBundleArgument}" not in replacing):
            problems.append("Build %s: the replacing section must name the app as it is "
                            "({appBundle}, {appBundleArgument}), not Bom.app" % name)
        if not inventory and (profile.get("replacing") or profile.get("plugins")):
            problems.append("Build %s has no list of files, so no plugins or replacing" % name)
    return problems


def validate(notices, licenses_dir, upstream, downloader, workflow):
    return (check_profiles(notices) + check_texts(notices, upstream, licenses_dir)
            + check_components(notices, upstream)
            + check_builds(notices, upstream, downloader, workflow))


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
            if profile in component.get("builds", []):
                for path in component.get("bundle", []):
                    listed[path] = component["name"]
    files = bundled_files(app)
    problems = ["Not in the open source notices of the %s build: %s" % (profile, path)
                for path in files if path not in listed]
    problems += ["In the open source notices of the %s build (%s) but not in the app: %s"
                 % (profile, listed[path], path) for path in sorted(listed) if path not in files]
    print("%d bundled files, %d listed for the %s build" % (len(files), len(listed), profile))
    return problems


def read(path, what):
    if not os.path.isfile(path):
        print("No %s at %s" % (what, path), file=sys.stderr)
        return None
    with open(path, encoding="utf-8") as f:
        return f.read()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--profile", choices=("qt6", "qt5"))
    parser.add_argument("--manifest", action="store_true", help="check the notices alone")
    parser.add_argument("--upstream", default=DEFAULT_UPSTREAM)
    parser.add_argument("--downloader", default=DEFAULT_DOWNLOADER)
    parser.add_argument("--workflow", default=DEFAULT_WORKFLOW)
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
    inputs = [read(notices_path, "notices"), read(args.upstream, "notices-upstream.json"),
              read(args.downloader, "download-plugins.ps1"), read(args.workflow, "build.yml")]
    if None in inputs:
        return 2
    notices_text, upstream_text, downloader, workflow = inputs
    notices = json.loads(notices_text)
    upstream = json.loads(upstream_text)

    licenses_dir = os.path.join(os.path.dirname(notices_path), "licenses")
    problems = validate(notices, licenses_dir, upstream, downloader, workflow)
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
