#!/usr/bin/env python3
"""Fails when the macOS app carries a library or plugin the open source notices don't list.

Usage: check-notices.py <App.app> <notices.json>

Every entry of Contents/Frameworks and every file in Contents/PlugIns/<kind>/ must match a
"bundle" pattern of a component in resources/notices/notices.json, so a new library or plugin
can't ship without its notice.
"""
import fnmatch
import json
import os
import sys


def bundled_files(app):
    contents = os.path.join(app, "Contents")
    found = []
    frameworks = os.path.join(contents, "Frameworks")
    if os.path.isdir(frameworks):
        found += ["Frameworks/" + name for name in sorted(os.listdir(frameworks))]
    plugins = os.path.join(contents, "PlugIns")
    if os.path.isdir(plugins):
        for kind in sorted(os.listdir(plugins)):
            folder = os.path.join(plugins, kind)
            if os.path.isdir(folder):
                found += ["PlugIns/%s/%s" % (kind, name) for name in sorted(os.listdir(folder))]
    return found


def main():
    app, notices = sys.argv[1], sys.argv[2]
    with open(notices, encoding="utf-8") as f:
        groups = json.load(f)["groups"]
    patterns = [pattern for group in groups for component in group["components"]
                for pattern in component.get("bundle", [])]
    files = bundled_files(app)
    unlisted = [path for path in files
                if not any(fnmatch.fnmatchcase(path, pattern) for pattern in patterns)]
    for path in unlisted:
        print("Not in the open source notices: " + path, file=sys.stderr)
    print("%d bundled files, %d not in the notices" % (len(files), len(unlisted)))
    return 1 if unlisted else 0


if __name__ == "__main__":
    sys.exit(main())
