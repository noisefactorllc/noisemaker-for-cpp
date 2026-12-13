import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from tests.gate import full_run_only


REPOSITORY_ROOT = Path(__file__).resolve().parents[1]
CONSUMER_ROOT = REPOSITORY_ROOT / "tests" / "cmake_package_consumer"


def _package_build_root(run_root, environment):
    if "NOISEMAKER_CMAKE_PACKAGE_BUILD" not in environment:
        return run_root / "build"

    workspace = Path(environment["GITHUB_WORKSPACE"]).resolve(strict=True)
    expected = Path(environment["RUNNER_TEMP"]).resolve(strict=True) / "noisemaker-package-build"
    build = Path(environment["NOISEMAKER_CMAKE_PACKAGE_BUILD"]).resolve(strict=True)
    if workspace != REPOSITORY_ROOT or build != expected:
        raise ValueError("package build must belong to this workspace and runner")
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8").splitlines()
    if (f"CMAKE_HOME_DIRECTORY:INTERNAL={workspace}" not in cache
            or f"CMAKE_CACHEFILE_DIR:INTERNAL={build}" not in cache
            or "CMAKE_BUILD_TYPE:STRING=Release" not in cache):
        raise ValueError("package build must use the checked-out source in Release mode")
    return build


class CMakePackageTests(unittest.TestCase):
    def test_package_build_refuses_foreign_source_and_directory(self):
        with tempfile.TemporaryDirectory() as raw:
            root = Path(raw).resolve()
            build = root / "noisemaker-package-build"
            build.mkdir()
            environment = {
                "GITHUB_WORKSPACE": str(REPOSITORY_ROOT),
                "RUNNER_TEMP": str(root),
                "NOISEMAKER_CMAKE_PACKAGE_BUILD": str(build),
            }
            self.assertEqual(root / "build", _package_build_root(root, {}))
            (build / "CMakeCache.txt").write_text(
                f"CMAKE_HOME_DIRECTORY:INTERNAL={root}\n"
                f"CMAKE_CACHEFILE_DIR:INTERNAL={build}\n"
                "CMAKE_BUILD_TYPE:STRING=Release\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "checked-out source"):
                _package_build_root(root, environment)
            environment["NOISEMAKER_CMAKE_PACKAGE_BUILD"] = str(root)
            with self.assertRaisesRegex(ValueError, "workspace and runner"):
                _package_build_root(root, environment)

    @full_run_only
    def test_installed_package_builds_external_consumer(self):
        environment = os.environ.copy()
        environment["PYTHONDONTWRITEBYTECODE"] = "1"

        with tempfile.TemporaryDirectory(prefix="noisemaker-cmake-package-") as raw:
            run_root = Path(raw).resolve()
            build_root = _package_build_root(run_root, environment)
            install_root = run_root / "prefix"
            consumer_build_root = run_root / "consumer-build"

            self._run(
                [
                    "cmake",
                    "-S",
                    str(REPOSITORY_ROOT),
                    "-B",
                    str(build_root),
                    "-DCMAKE_BUILD_TYPE=Release",
                    f"-DCMAKE_INSTALL_PREFIX={install_root}",
                ],
                environment,
            )
            self._run(
                ["cmake", "--build", str(build_root), "--target", "noisemaker-cpu", "--parallel", "2"],
                environment,
            )
            self._run(["cmake", "--install", str(build_root)], environment)

            self.assertTrue(
                (install_root / "lib/cmake/noisemaker-for-cpp/noisemaker-for-cppConfig.cmake").is_file()
            )
            self.assertTrue(
                (install_root / "include/noisemaker/generated/catalog.hpp").is_file()
            )

            def configure_consumer(destination):
                self._run(
                    ["cmake", "-S", str(CONSUMER_ROOT), "-B", str(destination),
                     "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_PREFIX_PATH={install_root}"],
                    environment,
                )

            configure_consumer(consumer_build_root)
            self._run(["cmake", "--build", str(consumer_build_root), "--parallel", "2"], environment)
            self._run([str(consumer_build_root / "noisemaker-package-consumer")], environment)

            # A fresh consumer must fail without the installed public header,
            # even while both the source and the library build remain intact.
            (install_root / "include/noisemaker/renderer.hpp").rename(run_root / "renderer.hpp")
            broken = run_root / "broken-consumer"
            configure_consumer(broken)
            result = subprocess.run(
                ["cmake", "--build", str(broken), "--parallel", "2"], env=environment,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            self.assertNotEqual(0, result.returncode, result.stdout)
            self.assertIn("renderer.hpp", result.stdout)

    @staticmethod
    def _run(command, environment):
        subprocess.run(command, check=True, env=environment)


if __name__ == "__main__":
    unittest.main()
