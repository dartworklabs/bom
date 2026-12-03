#!/usr/bin/env python3
"""The packaging gate, dist/scripts/check-notices.py, against apps built from the bundle lists in
tests/data (each file a stub with a Mach-O header), and against notices that are wrong in one
way each. Run by CTest as CheckNoticesTests."""
import contextlib
import copy
import io
import importlib.util
import json
import os
import shutil
import sys
import tempfile
import unittest

# The gate is loaded from the source tree, which gets no compiled copy of it
sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
GATE = os.path.join(REPO, "dist", "scripts", "check-notices.py")
NOTICES = os.path.join(REPO, "resources", "notices", "notices.json")
DOWNLOADER = os.path.join(REPO, "dist", "scripts", "download-plugins.ps1")

spec = importlib.util.spec_from_file_location("check_notices", GATE)
gate = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gate)

MACHO = b"\xcf\xfa\xed\xfe" + bytes(28)


def bundle_list(name):
    with open(os.path.join(HERE, "data", name), encoding="utf-8") as f:
        return [line.strip() for line in f if line.strip() and not line.startswith("#")]


RELEASE = bundle_list("macos-bundle-files.txt")
LEGACY = bundle_list("macos-legacy-bundle-files.txt")


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def make_app(root, files, linked_frameworks=False):
    """An app with a stub of each file, frameworks laid out as macdeployqt leaves them (with
    their Versions/Current and top-level links and resources), or as links to a framework
    elsewhere."""
    app = os.path.join(root, "Bom.app")
    contents = os.path.join(app, "Contents")
    write(os.path.join(contents, "Info.plist"), b"<plist/>")
    for path in files:
        parts = path.split("/")
        if len(parts) == 5 and parts[1].endswith(".framework"):
            framework, version, binary = parts[1], parts[3], parts[4]
            base = os.path.join(root, "kit", framework) if linked_frameworks else \
                os.path.join(contents, "Frameworks", framework)
            write(os.path.join(base, "Versions", version, binary), MACHO)
            write(os.path.join(base, "Versions", version, "Resources", "Info.plist"), b"<plist/>")
            os.symlink(version, os.path.join(base, "Versions", "Current"))
            os.symlink(os.path.join("Versions", "Current", binary), os.path.join(base, binary))
            os.symlink(os.path.join("Versions", "Current", "Resources"),
                       os.path.join(base, "Resources"))
            if linked_frameworks:
                os.makedirs(os.path.join(contents, "Frameworks"), exist_ok=True)
                os.symlink(base, os.path.join(contents, "Frameworks", framework))
        else:
            write(os.path.join(contents, path), MACHO)
    return app


def run(*argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        status = gate.main(list(argv))
    return status, out.getvalue() + err.getvalue()


class AppTests(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.root)

    def test_release_app_passes(self):
        app = make_app(self.root, RELEASE)
        status, output = run(app, NOTICES)
        self.assertEqual(status, 0, output)
        self.assertIn("%d bundled files, %d listed for the qt6 build" % (len(RELEASE),
                                                                          len(RELEASE)), output)

    def test_legacy_app_is_its_own_build_and_passes(self):
        app = make_app(self.root, LEGACY)
        status, output = run(app, NOTICES)
        self.assertEqual(status, 0, output)
        self.assertIn("listed for the qt5 build", output)

    def test_frameworks_that_are_links_count_once(self):
        app = make_app(self.root, LEGACY, linked_frameworks=True)
        status, output = run(app, NOTICES)
        self.assertEqual(status, 0, output)

    def test_files_that_are_not_libraries_are_left_alone(self):
        app = make_app(self.root, RELEASE)
        write(os.path.join(app, "Contents", "PlugIns", "imageformats", "README.txt"), b"text")
        write(os.path.join(app, "Contents", "Frameworks", "qt.conf"), b"[Paths]")
        self.assertEqual(run(app, NOTICES)[0], 0)

    def test_unknown_plugin_in_a_listed_folder_fails(self):
        app = make_app(self.root, RELEASE + ["PlugIns/platforms/libqminimal.dylib"])
        status, output = run(app, NOTICES)
        self.assertEqual(status, 1)
        self.assertIn("Not in the open source notices of the qt6 build: "
                      "PlugIns/platforms/libqminimal.dylib", output)

    def test_unknown_library_inside_a_listed_framework_fails(self):
        app = make_app(self.root, RELEASE)
        write(os.path.join(app, "Contents", "Frameworks", "QtCore.framework", "Versions", "A",
                           "libextra.dylib"), MACHO)
        status, output = run(app, NOTICES)
        self.assertEqual(status, 1)
        self.assertIn("Frameworks/QtCore.framework/Versions/A/libextra.dylib", output)

    def test_unknown_plugin_folder_fails(self):
        app = make_app(self.root, RELEASE + ["PlugIns/sqldrivers/libqsqlite.dylib"])
        self.assertEqual(run(app, NOTICES)[0], 1)

    def test_other_builds_library_fails(self):
        app = make_app(self.root, RELEASE + ["Frameworks/libKF5Archive.5.dylib"])
        status, output = run(app, NOTICES)
        self.assertEqual(status, 1)
        self.assertIn("Frameworks/libKF5Archive.5.dylib", output)

    def test_legacy_app_against_the_release_notices_fails(self):
        app = make_app(self.root, LEGACY)
        status, output = run("--profile", "qt6", app, NOTICES)
        self.assertEqual(status, 1)
        self.assertIn("PlugIns/imageformats/kimg_heif.so", output)

    def test_listed_file_missing_from_the_app_fails(self):
        app = make_app(self.root, [f for f in RELEASE if not f.endswith("kimg_heif.dylib")])
        status, output = run(app, NOTICES)
        self.assertEqual(status, 1)
        self.assertIn("but not in the app: PlugIns/imageformats/kimg_heif.dylib", output)

    def test_missing_input_is_an_error(self):
        self.assertEqual(run(os.path.join(self.root, "None.app"), NOTICES)[0], 2)
        os.makedirs(os.path.join(self.root, "Empty.app"))
        self.assertEqual(run(os.path.join(self.root, "Empty.app"), NOTICES)[0], 2)
        app = make_app(self.root, RELEASE)
        self.assertEqual(run(app, os.path.join(self.root, "none.json"))[0], 2)
        self.assertEqual(run()[0], 2)


class ManifestTests(unittest.TestCase):
    """Notices that are wrong in one way each: the checks find each."""

    def setUp(self):
        self.root = tempfile.mkdtemp()
        shutil.copytree(os.path.dirname(NOTICES), os.path.join(self.root, "notices"))
        self.notices_path = os.path.join(self.root, "notices", "notices.json")
        self.downloader = os.path.join(self.root, "download-plugins.ps1")
        shutil.copy(DOWNLOADER, self.downloader)
        with open(NOTICES, encoding="utf-8") as f:
            self.notices = json.load(f)

    def tearDown(self):
        shutil.rmtree(self.root)

    def problems(self, notices=None):
        with open(self.notices_path, "w", encoding="utf-8") as f:
            json.dump(notices or self.notices, f)
        status, output = run("--manifest", "--downloader", self.downloader, self.notices_path)
        return status, output

    def component(self, notices, name, build=None):
        for group in notices["groups"]:
            for component in group["components"]:
                if component["name"] == name and (build is None
                                                  or build in component.get("builds", [build])):
                    return component
        raise KeyError(name)

    def test_the_real_notices_pass(self):
        status, output = run("--manifest", NOTICES)
        self.assertEqual(status, 0, output)

    def test_a_changed_text_fails(self):
        path = os.path.join(self.root, "notices", "licenses", "x265-COPYING.txt")
        with open(path, "ab") as f:
            f.write(b"\n")
        status, output = self.problems()
        self.assertEqual(status, 1)
        self.assertIn("Text x265-COPYING: x265-COPYING.txt is not the file the notices name", output)

    def test_another_license_in_place_of_a_text_fails(self):
        # The MIT text stands in for x265's GPL, its checksum updated to match
        notices = copy.deepcopy(self.notices)
        source = os.path.join(self.root, "notices", "licenses", "brotli-LICENSE.txt")
        shutil.copy(source, os.path.join(self.root, "notices", "licenses", "x265-COPYING.txt"))
        notices["texts"]["x265-COPYING"]["sha256"] = notices["texts"]["brotli-LICENSE"]["sha256"]
        status, output = self.problems(notices)
        self.assertEqual(status, 1)
        self.assertIn("Text x265-COPYING: x265-COPYING.txt is not the text of GPL-2.0", output)

    def test_a_license_without_its_text_fails(self):
        notices = copy.deepcopy(self.notices)
        self.component(notices, "KImageFormats", "qt5")["texts"].remove("LGPL-2.1")
        status, output = self.problems(notices)
        self.assertEqual(status, 1)
        self.assertIn("KImageFormats 5.116.0: no text of LGPL-2.1", output)

    def test_a_label_the_texts_dont_back_fails(self):
        notices = copy.deepcopy(self.notices)
        self.component(notices, "x265")["license"] = "MIT"
        self.assertIn("x265 4.1: no text of MIT", self.problems(notices)[1])

    def test_a_source_at_another_version_fails(self):
        notices = copy.deepcopy(self.notices)
        self.component(notices, "libheif")["source"] = \
            "https://github.com/strukturag/libheif/archive/master.tar.gz"
        status, output = self.problems(notices)
        self.assertEqual(status, 1)
        self.assertIn("libheif: its source", output)

    def test_a_file_with_two_owners_fails(self):
        notices = copy.deepcopy(self.notices)
        self.component(notices, "QtApng")["bundle"].append("PlugIns/imageformats/libqgif.dylib")
        status, output = self.problems(notices)
        self.assertEqual(status, 1)
        self.assertIn("PlugIns/imageformats/libqgif.dylib is listed by", output)

    def test_a_text_from_a_branch_fails(self):
        notices = copy.deepcopy(self.notices)
        notices["texts"]["comfortaa-OFL"]["from"] = [
            "https://github.com/alexeiva/comfortaa/blob/master/OFL.txt"]
        self.assertIn("is not at a fixed version", self.problems(notices)[1])

    def test_a_codec_inside_a_plugin_the_build_lacks_fails(self):
        notices = copy.deepcopy(self.notices)
        self.component(notices, "x265")["inside"] = ["PlugIns/imageformats/kimg_hevc"]
        self.assertIn("x265 is inside PlugIns/imageformats/kimg_hevc", self.problems(notices)[1])

    def test_a_license_the_gate_cant_check_fails(self):
        notices = copy.deepcopy(self.notices)
        notices["texts"]["brotli-LICENSE"]["spdx"] = ["WTFPL"]
        self.assertIn("no signature for WTFPL", self.problems(notices)[1])

    def test_an_archive_pinned_otherwise_fails(self):
        with open(self.downloader, encoding="utf-8") as f:
            script = f.read()
        with open(self.downloader, "w", encoding="utf-8") as f:
            f.write(script.replace("fc30f3049dd451b5", "0000000000000000"))
        status, output = self.problems()
        self.assertEqual(status, 1)
        self.assertIn("download-plugins.ps1 pins kimageformats-macos-14-6.8.3.zip", output)

    def test_an_unused_text_fails(self):
        notices = copy.deepcopy(self.notices)
        self.component(notices, "Brotli")["texts"] = ["lcms2-LICENSE"]
        self.assertIn("Text brotli-LICENSE is not used", self.problems(notices)[1])


if __name__ == "__main__":
    unittest.main()
