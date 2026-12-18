#!/usr/bin/env python3
"""Assemble the SpBridge release package for distribution.

Outputs (under --out, default: dist/):
  SpBridge-<version>-windows-x64/          staged folder (GameHelper.exe + runtime/ + plugins)
  SpBridge-<version>-windows-x64.zip       portable release archive
  SHA256SUMS.txt                           checksums of the release archive and plugin zips
  repo/pluginmaster.json                   Backlane online plugin index (5 category plugins)
  repo/zips/<plugin-id>-<plugin-version>.zip  per-plugin archives (manifest.json at zip root)

Usage:
  python tools/package_release.py ^
      --runtime E:/path/to/backlane-stage ^
      --plugin-build build/package ^
      --repo-base https://github.com/<owner>/<repo>/releases/download/v1.0.2
      --repo-url  https://github.com/<owner>/<repo>
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import sys
import zipfile
from pathlib import Path

PLUGIN_PACKAGES = [
    "SpBridge1Combat",
    "SpBridge2Movement",
    "SpBridge3World",
    "SpBridge4Automation",
    "SpBridge5Display",
]

# Neutral directory names used inside the released runtime (no product prefix).
PLUGIN_STAGE_NAMES = {
    "SpBridge1Combat": "combat",
    "SpBridge2Movement": "movement",
    "SpBridge3World": "world",
    "SpBridge4Automation": "automation",
    "SpBridge5Display": "display",
}


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def copy_tree(src: Path, dst: Path) -> None:
    if not src.exists():
        return
    shutil.copytree(src, dst, dirs_exist_ok=True)


def zip_dir(src: Path, zip_path: Path, arc_root: str | None = None) -> None:
    zip_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for file in sorted(src.rglob("*")):
            if not file.is_file():
                continue
            rel = file.relative_to(src).as_posix()
            name = f"{arc_root}/{rel}" if arc_root else rel
            archive.write(file, name)


def load_json(path: Path):
    with path.open("r", encoding="utf-8-sig") as handle:
        return json.load(handle)


def main() -> int:
    parser = argparse.ArgumentParser(description="Build SpBridge release package")
    parser.add_argument("--version", default="1.0.2", help="Release version (default 1.0.2)")
    parser.add_argument("--repo", default=str(Path(__file__).resolve().parent.parent),
                        help="sp-bridge repository root")
    parser.add_argument("--runtime", required=True,
                        help="Backlane stage directory containing Backlane/Backlane.Core.dll")
    parser.add_argument("--plugin-build", default=None,
                        help="Directory with core/ and SpBridge1Combat..5Display packages "
                             "(default: <repo>/build/package)")
    parser.add_argument("--launcher", default=None,
                        help="GameHelper.exe (default: <repo>/bin/GameHelper.exe)")
    parser.add_argument("--out", default=None, help="Output directory (default: <repo>/dist)")
    parser.add_argument("--repo-base", default="",
                        help="HTTPS base URL for per-plugin zips (pluginmaster.json links)")
    parser.add_argument("--repo-url", default="",
                        help="Project repository URL for pluginmaster RepoUrl; derived from --repo-base when omitted")
    args = parser.parse_args()

    repo = Path(args.repo).resolve()
    runtime = Path(args.runtime).resolve()
    plugin_build = Path(args.plugin_build).resolve() if args.plugin_build else repo / "build" / "package"
    launcher = Path(args.launcher).resolve() if args.launcher else repo / "bin" / "GameHelper.exe"
    out = Path(args.out).resolve() if args.out else repo / "dist"
    version = args.version
    package_name = f"SpBridge-{version}-windows-x64"
    stage = out / package_name

    # ---- Validate inputs ------------------------------------------------------------------
    core_dll = plugin_build / "core" / "SpBridgeCore.dll"
    if not launcher.is_file():
        print(f"missing launcher: {launcher}", file=sys.stderr)
        return 1
    if not core_dll.is_file():
        print(f"missing core: {core_dll}", file=sys.stderr)
        return 1
    if not (runtime / "Backlane" / "Backlane.Core.dll").is_file():
        print(f"missing runtime: {runtime / 'Backlane' / 'Backlane.Core.dll'}", file=sys.stderr)
        return 1
    if not (runtime / "backlane-inject.exe").is_file():
        print(f"missing injector: {runtime / 'backlane-inject.exe'}", file=sys.stderr)
        return 1

    plugins: list[dict] = []
    for pkg in PLUGIN_PACKAGES:
        pkg_dir = plugin_build / pkg
        manifest_path = pkg_dir / "manifest.json"
        if not manifest_path.is_file() or not (pkg_dir / "plugin.dll").is_file():
            print(f"missing plugin package: {pkg_dir}", file=sys.stderr)
            return 1
        manifest = load_json(manifest_path)
        plugin_version = str(manifest.get("version", version))
        if not plugin_version:
            print(f"missing plugin version for {pkg}", file=sys.stderr)
            return 1
        plugins.append({"package": pkg, "dir": pkg_dir, "manifest": manifest,
                        "version": plugin_version})

    # ---- Stage the release folder ---------------------------------------------------------
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir(parents=True)

    shutil.copy2(launcher, stage / "GameHelper.exe")
    shutil.copy2(runtime / "backlane-inject.exe", stage / "runtime-loader.exe")
    shutil.copy2(repo / "GameHelper.ini", stage / "GameHelper.ini")
    for name in ("README.md", "LICENSE", "NOTICE"):
        shutil.copy2(repo / name, stage / name)
    docs_dir = stage / "docs"
    docs_dir.mkdir()
    for doc in sorted((repo / "docs").glob("*.md")):
        shutil.copy2(doc, docs_dir / doc.name)

    # Runtime (clean: no logs, caches, crash dumps or local state).
    runtime_dst = stage / "runtime"
    runtime_dst.mkdir()
    for name in ("Backlane.Core.dll", "SpBridgeCore.dll", "plugin-repositories.json"):
        shutil.copy2(runtime / "Backlane" / name, runtime_dst / name)
    for name in ("LICENSE", "NOTICE"):
        if (runtime / name).is_file():
            shutil.copy2(runtime / name, runtime_dst / name)
    for name in ("assets", "locales", "profiles"):
        copy_tree(runtime / "Backlane" / name, runtime_dst / name)

    # Runtime config: keep host settings/themes, regenerate plugin enablement with our plugins.
    config_dst = runtime_dst / "config"
    config_dst.mkdir()
    if (runtime / "Backlane" / "config" / "platform-settings.json").is_file():
        shutil.copy2(runtime / "Backlane" / "config" / "platform-settings.json", config_dst)
    copy_tree(runtime / "Backlane" / "config" / "themes", config_dst / "themes")
    enablement = {
        "defaultEnabled": False,
        "plugins": {entry["manifest"]["id"]: False for entry in plugins},
        "schemaVersion": 1,
    }
    (config_dst / "plugin-enablement.json").write_text(
        json.dumps(enablement, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    # Category plugins.
    plugins_dst = runtime_dst / "plugins"
    plugins_dst.mkdir()
    for entry in plugins:
        target = plugins_dst / PLUGIN_STAGE_NAMES[entry["package"]]
        target.mkdir()
        shutil.copy2(entry["dir"] / "manifest.json", target / "manifest.json")
        shutil.copy2(entry["dir"] / "plugin.dll", target / "plugin.dll")
        copy_tree(entry["dir"] / "lua", target / "lua")

    # ---- Portable release archive ---------------------------------------------------------
    release_zip = out / f"{package_name}.zip"
    if release_zip.exists():
        release_zip.unlink()
    zip_dir(stage, release_zip, package_name)

    checksums: list[tuple[str, str]] = [(release_zip.name, sha256_file(release_zip))]

    # ---- Online plugin repository artifacts ------------------------------------------------
    repo_dir = out / "repo"
    if repo_dir.exists():
        shutil.rmtree(repo_dir)
    zips_dir = repo_dir / "zips"
    zips_dir.mkdir(parents=True)
    base = args.repo_base.rstrip("/")
    repo_url = args.repo_url.rstrip("/")
    if not repo_url and base:
        match = re.match(r"^(https://github\.com/[^/]+/[^/]+)", base)
        if match:
            repo_url = match.group(1)
    index: list[dict] = []
    for entry in plugins:
        manifest = entry["manifest"]
        plugin_id = manifest["id"]
        plugin_version = entry["version"]
        zip_name = f"{plugin_id}-{plugin_version}.zip"
        zip_path = zips_dir / zip_name
        zip_dir(entry["dir"], zip_path)
        checksums.append((f"repo/zips/{zip_name}", sha256_file(zip_path)))
        if base:
            download = f"{base}/{zip_name}"
        elif repo_url:
            download = f"{repo_url}/releases/download/v{version}/{zip_name}"
        else:
            download = f"https://github.com/OWNER/REPO/releases/download/v{version}/{zip_name}"
        index.append({
            "Name": manifest.get("name", plugin_id),
            "InternalName": plugin_id,
            "Version": plugin_version,
            "Author": manifest.get("author", "SpBridge"),
            "Punchline": manifest.get("description", ""),
            "Description": manifest.get("description", ""),
            "Games": manifest.get("games", ["sp"]),
            "ApiMajor": manifest.get("api", {}).get("major", 1),
            "Tags": ["spbridge"],
            "RepoUrl": repo_url,
            "DownloadLinkInstall": download,
            "DownloadLinkUpdate": download,
            "AcceptsFeedback": False,
        })
    (repo_dir / "pluginmaster.json").write_text(
        json.dumps(index, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    with (out / "SHA256SUMS.txt").open("w", encoding="utf-8", newline="\n") as handle:
        for name, digest in checksums:
            handle.write(f"{digest}  {name}\n")

    # ---- Report ---------------------------------------------------------------------------
    total = sum(f.stat().st_size for f in stage.rglob("*") if f.is_file())
    print(f"release folder : {stage}")
    print(f"release zip    : {release_zip} ({release_zip.stat().st_size / (1 << 20):.1f} MiB)")
    print(f"staged files   : {sum(1 for f in stage.rglob('*') if f.is_file())} "
          f"({total / (1 << 20):.1f} MiB)")
    print(f"plugin index   : {repo_dir / 'pluginmaster.json'} ({len(index)} plugins)")
    print(f"checksums      : {out / 'SHA256SUMS.txt'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
