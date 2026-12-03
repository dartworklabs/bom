#!/usr/bin/env python3
"""The packaging gate, dist/scripts/check-notices.py, against apps built from the bundle lists in
tests/data (each file a stub with a Mach-O header), and against notices that are wrong in one
way each. Run by CTest as CheckNoticesTests."""
import contextlib
import copy
import hashlib
import io
import importlib.util
import json
import os
import re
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
UPSTREAM = os.path.join(REPO, "dist", "notices-upstream.json")
WORKFLOW = os.path.join(REPO, ".github", "workflows", "build.yml")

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
    """Notices that are wrong in one way each: the checks find each. The notices, the upstream
    pins, the downloader and the workflow are copies, so a test can change any of them."""

    def setUp(self):
        self.root = tempfile.mkdtemp()
        shutil.copytree(os.path.dirname(NOTICES), os.path.join(self.root, "notices"))
        self.notices_path = os.path.join(self.root, "notices", "notices.json")
        self.files = {}
        for name, source in (("upstream", UPSTREAM), ("downloader", DOWNLOADER),
                             ("workflow", WORKFLOW)):
            self.files[name] = os.path.join(self.root, os.path.basename(source))
            shutil.copy(source, self.files[name])
        with open(NOTICES, encoding="utf-8") as f:
            self.notices = json.load(f)
        with open(UPSTREAM, encoding="utf-8") as f:
            self.upstream = json.load(f)

    def tearDown(self):
        shutil.rmtree(self.root)

    def problems(self, notices=None, upstream=None):
        with open(self.notices_path, "w", encoding="utf-8") as f:
            json.dump(notices or self.notices, f)
        with open(self.files["upstream"], "w", encoding="utf-8") as f:
            json.dump(upstream or self.upstream, f)
        return run("--manifest", "--upstream", self.files["upstream"], "--downloader",
                   self.files["downloader"], "--workflow", self.files["workflow"],
                   self.notices_path)

    def edit(self, name, old, new):
        with open(self.files[name], encoding="utf-8") as f:
            text = f.read()
        self.assertIn(old, text)
        with open(self.files[name], "w", encoding="utf-8") as f:
            f.write(text.replace(old, new))

    def write_text(self, file, data):
        with open(os.path.join(self.root, "notices", "licenses", file), "wb") as f:
            f.write(data)

    def component(self, notices, name, build=None):
        for group in notices["groups"]:
            for component in group["components"]:
                if component["name"] == name and (build is None or build in component["builds"]):
                    return component
        raise KeyError(name)

    def test_the_real_notices_pass(self):
        status, output = run("--manifest", NOTICES)
        self.assertEqual(status, 0, output)
        self.assertEqual(self.problems()[0], 0)

    # The review's two mutations: a wrong source at the right version, and x265's GPL cut down
    # to its title, with the checksum beside it updated (the notices now keep none)
    def test_a_wrong_source_at_the_same_version_fails(self):
        notices = copy.deepcopy(self.notices)
        self.component(notices, "libheif")["source"] = \
            "https://example.invalid/libheif/v1.19.8.tar.gz"
        status, output = self.problems(notices)
        self.assertEqual(status, 1)
        self.assertIn("libheif (qt6 build): its source https://example.invalid/libheif/"
                      "v1.19.8.tar.gz is not the pinned https://github.com/strukturag/libheif/"
                      "archive/v1.19.8.tar.gz", output)

    def test_a_license_cut_to_its_title_fails(self):
        notices = copy.deepcopy(self.notices)
        truncated = b"GNU GENERAL PUBLIC LICENSE\nVersion 2, June 1991\n"
        self.write_text("x265-COPYING.txt", truncated)
        notices["texts"]["x265-COPYING"]["sha256"] = hashlib.sha256(truncated).hexdigest()
        status, output = self.problems(notices)
        self.assertEqual(status, 1)
        self.assertIn("Text x265-COPYING: x265-COPYING.txt is not the upstream file pinned for "
                      "it", output)
        self.assertIn("Text x265-COPYING: x265-COPYING.txt is not the whole text of GPL-2.0",
                      output)

    def test_a_license_cut_to_its_title_fails_with_its_pin_changed_too(self):
        upstream = copy.deepcopy(self.upstream)
        truncated = b"GNU GENERAL PUBLIC LICENSE\nVersion 2, June 1991\n"
        self.write_text("x265-COPYING.txt", truncated)
        upstream["texts"]["x265-COPYING.txt"]["sha256"] = hashlib.sha256(truncated).hexdigest()
        status, output = self.problems(upstream=upstream)
        self.assertEqual(status, 1)
        self.assertIn("x265-COPYING.txt is not the whole text of GPL-2.0", output)

    def test_another_license_in_place_of_a_text_fails(self):
        # The MIT text stands in for x265's GPL, its pin changed to match
        upstream = copy.deepcopy(self.upstream)
        source = os.path.join(self.root, "notices", "licenses", "brotli-LICENSE.txt")
        shutil.copy(source, os.path.join(self.root, "notices", "licenses", "x265-COPYING.txt"))
        upstream["texts"]["x265-COPYING.txt"]["sha256"] = \
            upstream["texts"]["brotli-LICENSE.txt"]["sha256"]
        status, output = self.problems(upstream=upstream)
        self.assertEqual(status, 1)
        self.assertIn("x265-COPYING.txt is not the whole text of GPL-2.0", output)

    def test_a_text_from_elsewhere_than_its_pin_fails(self):
        notices = copy.deepcopy(self.notices)
        notices["texts"]["x265-COPYING"]["from"] = [
            "https://bitbucket.org/multicoreware/x265_git/raw/3.6/COPYING"]
        self.assertIn("the pin says https://bitbucket.org/multicoreware/x265_git/raw/4.1/COPYING",
                      self.problems(notices)[1])

    def test_a_version_moved_in_the_notices_alone_fails(self):
        notices = copy.deepcopy(self.notices)
        heif = self.component(notices, "libheif")
        heif["version"] = "1.20.0"
        heif["source"] = "https://github.com/strukturag/libheif/archive/v1.20.0.tar.gz"
        status, output = self.problems(notices)
        self.assertEqual(status, 1)
        self.assertIn("libheif (qt6 build): version 1.20.0, pinned 1.19.8", output)

    def test_the_other_builds_kde_source_fails(self):
        notices = copy.deepcopy(self.notices)
        kde = self.component(notices, "KImageFormats", "qt5")
        kde["source"] = "https://download.kde.org/stable/frameworks/6.14/kimageformats-6.14.0.tar.xz"
        self.assertIn("KImageFormats (qt5 build): its source", self.problems(notices)[1])

    def test_a_copyleft_component_without_a_source_fails(self):
        notices = copy.deepcopy(self.notices)
        del self.component(notices, "LibRaw")["source"]
        self.assertIn("LibRaw: under LGPL-2.1-only but gives no source", self.problems(notices)[1])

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

    def test_a_file_with_two_owners_fails(self):
        notices = copy.deepcopy(self.notices)
        self.component(notices, "QtApng")["bundle"].append("PlugIns/imageformats/libqgif.dylib")
        status, output = self.problems(notices)
        self.assertEqual(status, 1)
        self.assertIn("PlugIns/imageformats/libqgif.dylib is listed by", output)

    def test_a_text_from_a_branch_fails(self):
        notices = copy.deepcopy(self.notices)
        upstream = copy.deepcopy(self.upstream)
        branch = "https://github.com/alexeiva/comfortaa/blob/master/OFL.txt"
        notices["texts"]["comfortaa-OFL"]["from"] = [branch]
        upstream["texts"]["comfortaa-OFL.txt"]["url"] = branch
        self.assertIn("is not at a fixed version", self.problems(notices, upstream)[1])

    def test_a_codec_inside_a_plugin_the_build_lacks_fails(self):
        notices = copy.deepcopy(self.notices)
        self.component(notices, "x265")["inside"] = ["PlugIns/imageformats/kimg_hevc"]
        self.assertIn("x265 is inside PlugIns/imageformats/kimg_hevc", self.problems(notices)[1])

    def test_a_license_the_gate_cant_check_fails(self):
        notices = copy.deepcopy(self.notices)
        notices["texts"]["brotli-LICENSE"]["spdx"] = ["WTFPL"]
        self.assertIn("no signature for WTFPL", self.problems(notices)[1])

    def test_an_archive_pinned_otherwise_fails(self):
        upstream = copy.deepcopy(self.upstream)
        upstream["plugins"]["archives"]["kimageformats-macos-14-6.8.3.zip"] = "0" * 64
        status, output = self.problems(upstream=upstream)
        self.assertEqual(status, 1)
        self.assertIn("Build qt6: notices-upstream.json pins kimageformats-macos-14-6.8.3.zip to "
                      + "0" * 64, output)

    def test_a_build_the_workflow_doesnt_make_fails(self):
        self.edit("workflow", "runner: 'macos-15'\n            qtVersion: '6.8.3'",
                  "runner: 'macos-15'\n            qtVersion: '6.9.0'")
        self.assertIn("Build qt6: build.yml builds on macos-15 with Qt 6.9.0, the pins say "
                      "6.8.3", self.problems()[1])

    def test_archives_the_downloader_doesnt_take_fail(self):
        notices = copy.deepcopy(self.notices)
        notices["profiles"]["qt5"]["plugins"][0]["name"] = "kimageformats-macos-12-5.15.2.zip"
        self.assertIn("Build qt5: the notices name the archives", self.problems(notices)[1])

    def test_an_unused_text_fails(self):
        notices = copy.deepcopy(self.notices)
        self.component(notices, "Brotli")["texts"] = ["lcms2-LICENSE"]
        self.assertIn("Text brotli-LICENSE is not used", self.problems(notices)[1])

    def test_a_fixed_app_name_in_the_instructions_fails(self):
        notices = copy.deepcopy(self.notices)
        notices["profiles"]["qt6"]["replacing"][-1] = "`codesign --force --deep --sign - Bom.app`"
        self.assertIn("Build qt6: the replacing section must name the app as it is",
                      self.problems(notices)[1])

    def test_missing_pins_are_an_error(self):
        status = run("--manifest", "--upstream", os.path.join(self.root, "none.json"), NOTICES)[0]
        self.assertEqual(status, 2)

    # The downloader takes the release and the checksums from the pins and nothing else
    def test_the_real_downloader_reads_the_pins(self):
        with open(DOWNLOADER, encoding="utf-8") as f:
            script = f.read()
        self.assertEqual(gate.check_downloader(script), [])
        self.assertNotIn("https://", script)
        self.assertIsNone(re.search(r"[0-9a-f]{64}", script))

    def test_the_download_address_set_to_another_release_fails(self):
        # The review's round-4 mutation: the address the download uses, changed directly
        self.edit("downloader", '$downloadUrl = "$release$artifactName"',
                  '$downloadUrl = "https://github.com/jurplel/kimageformats-binaries/releases/'
                  'download/next/$artifactName"')
        status, output = self.problems()
        self.assertEqual(status, 1)
        self.assertIn("download-plugins.ps1 doesn't download <release><archive name>", output)
        self.assertIn("download-plugins.ps1 has an address of its own: https://github.com/jurplel/"
                      "kimageformats-binaries/releases/download/next/$artifactName", output)
        self.assertIn("download-plugins.ps1 names a kimageformats-binaries release itself",
                      output)

    def test_a_downloader_that_downloads_from_elsewhere_fails(self):
        self.edit("downloader", "Invoke-WebRequest -URI $downloadUrl",
                  "Invoke-WebRequest -URI ($downloadUrl -replace '/cont/', '/next/')")
        self.assertIn("download-plugins.ps1 doesn't download that address",
                      self.problems()[1])

    def test_a_downloader_with_its_own_checksums_fails(self):
        self.edit("downloader", "$pinnedArchives = $upstream.plugins.archives",
                  "$pinnedArchives = @{ 'kimageformats-macos-14-6.8.3.zip' = '" + "1" * 64
                  + "' }")
        output = self.problems()[1]
        self.assertIn("download-plugins.ps1 doesn't take the archives from its plugins.archives",
                      output)
        self.assertIn("download-plugins.ps1 has a checksum of its own: " + "1" * 64, output)

    def test_a_downloader_that_doesnt_read_the_pins_fails(self):
        self.edit("downloader", "| ConvertFrom-Json", "| Out-String")
        self.assertIn("download-plugins.ps1 doesn't parse it", self.problems()[1])

    def test_another_pinned_release_fails(self):
        upstream = copy.deepcopy(self.upstream)
        upstream["plugins"]["release"] = upstream["plugins"]["release"].replace("/cont/", "/next/")
        self.assertIn("Build qt6: the source note doesn't give kimageformats-macos-14-6.8.3.zip's "
                      "address and SHA-256", self.problems(upstream=upstream)[1])

    def test_pins_the_downloader_cant_parse_fail(self):
        upstream = copy.deepcopy(self.upstream)
        upstream["plugins"]["Archives"] = {}
        self.assertIn("differ only by case", self.problems(upstream=upstream)[1])

    # Every macOS row of the workflow, however it is quoted
    def test_a_second_macos_build_on_the_same_runner_fails(self):
        self.edit("workflow", "          - runner: 'macos-15-intel'",
                  "          - runner: 'macos-15'\n            qtVersion: '6.9.0'\n"
                  "          - runner: 'macos-15-intel'")
        output = self.problems()[1]
        self.assertIn("build.yml builds on macos-15 with Qt 6.9.0, which notices-upstream.json "
                      "doesn't pin", output)
        self.assertIn("Build qt6: build.yml builds on macos-15 with Qt 6.8.3, 6.9.0", output)

    def test_a_double_quoted_macos_row_fails(self):
        # The review's round-4 workflow probe
        self.edit("workflow", "          - runner: 'macos-15-intel'",
                  '          - runner: "macos-15"\n            qtVersion: "6.9.0"\n'
                  "          - runner: 'macos-15-intel'")
        status, output = self.problems()
        self.assertEqual(status, 1)
        self.assertIn("build.yml builds on macos-15 with Qt 6.9.0, which notices-upstream.json "
                      "doesn't pin", output)

    def test_a_plain_macos_row_fails(self):
        self.edit("workflow", "          - runner: 'macos-15-intel'",
                  "          - runner: macos-15  # plain\n            qtVersion: 6.9.0\n"
                  "          - runner: 'macos-15-intel'")
        self.assertIn("build.yml builds on macos-15 with Qt 6.9.0, which notices-upstream.json "
                      "doesn't pin", self.problems()[1])

    def test_a_row_the_gate_cant_read_fails(self):
        self.edit("workflow", "          - runner: 'macos-15-intel'",
                  "          - runner: *macRunner\n            qtVersion: '6.9.0'\n"
                  "          - runner: 'macos-15-intel'")
        status, output = self.problems()
        self.assertEqual(status, 1)
        self.assertIn("build.yml has a matrix row check-notices.py can't read: runner: "
                      "*macRunner", output)

    def test_a_runner_outside_the_matrix_rows_fails(self):
        self.edit("workflow", "    runs-on: ${{ matrix.runner }}",
                  "    runs-on: ${{ matrix.runner }}\n    container:\n      runner: 'macos-15'")
        self.assertIn("build.yml names a runner outside the matrix rows", self.problems()[1])

    def test_archive_checksums_missing_everywhere_fail(self):
        notices = copy.deepcopy(self.notices)
        upstream = copy.deepcopy(self.upstream)
        for profile in notices["profiles"].values():
            for archive in profile.get("plugins", []):
                archive["sha256"] = ""
        for name in upstream["plugins"]["archives"]:
            upstream["plugins"]["archives"][name] = ""
        output = self.problems(notices, upstream)[1]
        self.assertIn("Build qt6: the notices give kimageformats-macos-14-6.8.3.zip no SHA-256",
                      output)
        self.assertIn("notices-upstream.json pins kimageformats-macos-14-6.8.3.zip to '', not a "
                      "SHA-256", output)

    def test_a_codec_pinned_by_another_vcpkg_fails(self):
        upstream = copy.deepcopy(self.upstream)
        upstream["sources"]["x265"]["pinnedBy"] = \
            "https://github.com/microsoft/vcpkg/blob/master/ports/x265/vcpkg.json"
        self.assertIn("x265 is pinned by https://github.com/microsoft/vcpkg/blob/master/ports/"
                      "x265/vcpkg.json, not by vcpkg at", self.problems(upstream=upstream)[1])

    def test_a_source_note_without_the_vcpkg_revision_fails(self):
        notices = copy.deepcopy(self.notices)
        profile = notices["profiles"]["qt5"]
        profile["sourceNote"] = profile["sourceNote"].replace("8f54ef5", "1234567")
        self.assertIn("Build qt5: the source note doesn't name revision 8f54ef5",
                      self.problems(notices)[1])

    def test_a_build_whose_qt_isnt_the_pinned_one_fails(self):
        notices = copy.deepcopy(self.notices)
        notices["profiles"]["qt6"]["qt"] = "6.9.0"
        self.assertIn("Build qt6: its Qt and title don't name Qt 6.8.3", self.problems(notices)[1])


if __name__ == "__main__":
    unittest.main()
