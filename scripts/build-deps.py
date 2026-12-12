"""Fetch the CEF and Qt binaries pinned by the OBS source checkout."""
import hashlib
import json
import platform
import subprocess
from pathlib import Path

obs = Path("obs-studio").resolve()
deps = json.loads((obs / "buildspec.json").read_text())["dependencies"]
mac = platform.system() == "Darwin"
if (platform.system(), platform.machine()) not in [("Windows", "AMD64"), ("Darwin", "arm64")]:
    raise SystemExit("Expected a Windows x64 or macOS arm64 runner")


def run(*args):
    print(*args, flush=True)
    subprocess.run(args, check=True)


def download(name, target, filename, dest):
    spec = deps[name]
    url = spec["baseUrl"]
    if name != "cef":
        url += "/" + spec["version"]
    run("curl", "-fL", "--retry", "3", "-sS", "-o", filename, url + "/" + filename)
    with open(filename, "rb") as archive:
        if hashlib.file_digest(archive, "sha256").hexdigest() != spec["hashes"][target]:
            raise ValueError("Invalid digest for " + filename)
    Path(dest).mkdir(exist_ok=True)
    run("tar", "-xf", filename, "-C", dest)


if mac:
    download("prebuilt", "macos-universal", "macos-deps-2025-08-23-universal.tar.xz", "obs-deps")
    download("qt6", "macos-universal", "macos-deps-qt6-2025-08-23-universal.tar.xz", "qt")
    download("cef", "macos-arm64", "cef_binary_6533_macos_arm64_v5.tar.xz", "cef")
    run("cmake", "-S", "cef", "-B", "cef/build", "-DPROJECT_ARCH=arm64",
        "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_POLICY_VERSION_MINIMUM=3.5",
        "-DCMAKE_CXX_FLAGS=-Wno-error=deprecated-declarations -Wno-error=deprecated-builtins")
    run("cmake", "--build", "cef/build", "--target", "libcef_dll_wrapper", "--parallel", "3")
else:
    run("cmake", "-S", obs, "-B", obs / "build_x64", "-A", "x64",
        "-DENABLE_PLUGINS=OFF", "-DENABLE_FRONTEND=OFF", "-DENABLE_BROWSER=ON",
        "-DENABLE_SCRIPTING=OFF", "-DENABLE_VIRTUALCAM=OFF", "-DENABLE_UPDATER=OFF",
        "-DENABLE_WERROR=OFF", "-DOBS_VERSION_OVERRIDE=32.0.2")
    run("cmake", "--build", obs / "build_x64", "--config", "Release",
        "--target", "obs-frontend-api", "--parallel", "3")
    cef = obs / ".deps/cef_binary_6533_windows_x64"
    if (cef / "build/libcef_dll_wrapper/Release/libcef_dll_wrapper.lib").exists():
        raise SystemExit(0)
    run("cmake", "--fresh", "-S", cef, "-B", cef / "build", "-A", "x64",
        "-DCMAKE_POLICY_VERSION_MINIMUM=3.5", "-DPROJECT_ARCH=x86_64")
    run("cmake", "--build", cef / "build", "--config", "Release",
        "--target", "libcef_dll_wrapper", "--parallel", "3")
