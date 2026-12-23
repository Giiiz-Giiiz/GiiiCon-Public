"""`giii sbom`: SPDX 2.3 SBOM and third-party notice for a firmware build.

Components come from the build's project_description.json (what was actually
linked). Licenses come from licenses/ledger.json; a third-party component that
is not in the ledger fails the command so the ledger cannot silently go stale.
"""

from __future__ import annotations

import hashlib
import json
import re
from datetime import UTC, datetime
from pathlib import Path
from typing import Any

import yaml

from .common import Report, git, load_json, load_lock, repo_root

NAMESPACE = "https://github.com/Giiiz-Giiiz/GiiiCon/spdx"


def _spdx_id(name: str) -> str:
    return "SPDXRef-" + re.sub(r"[^A-Za-z0-9.-]", "-", name)


def _sbom_yml(component_dir: Path) -> dict[str, Any] | None:
    for candidate in [component_dir / "sbom.yml", *sorted(component_dir.glob("*/sbom.yml"))]:
        if candidate.is_file():
            return yaml.safe_load(candidate.read_text()) or {}
    return None


def _created(root: Path) -> str:
    ts = git(root, "log", "-1", "--format=%ct")
    when = datetime.fromtimestamp(int(ts), UTC) if ts else datetime(1970, 1, 1, tzinfo=UTC)
    return when.strftime("%Y-%m-%dT%H:%M:%SZ")


def _vendor_url(root: Path, name: str) -> str:
    return load_json(root / "third_party" / name / "VENDOR.json").get("url", "NOASSERTION")


def classify(root: Path, idf_path: Path, comp_dir: Path) -> str:
    if comp_dir.is_relative_to(root):
        return "managed" if "managed_components" in comp_dir.parts else "giiicon"
    if comp_dir.is_relative_to(idf_path):
        return "esp-idf"
    return "external"


def generate(build_dir: Path, root: Path | None = None) -> tuple[Report, dict[str, Any], str]:
    root = root or repo_root()
    r = Report("sbom")
    lock = load_lock(root)
    ledger = load_json(root / "licenses" / "ledger.json")
    desc = load_json(build_dir / "project_description.json")
    idf_path = Path(desc["idf_path"]).resolve()
    managed_lock = lock.get("components", {}).get("managed", {})

    project_ver = git(root, "rev-parse", "HEAD") or "unknown"
    app_bin = build_dir / desc["app_bin"]
    bin_sha = hashlib.sha256(app_bin.read_bytes()).hexdigest()
    project = ledger["project"]
    packages: list[dict[str, Any]] = [
        {
            "name": "giiicon-firmware",
            "SPDXID": "SPDXRef-giiicon-firmware",
            "versionInfo": project_ver,
            "downloadLocation": f"git+https://github.com/Giiiz-Giiiz/GiiiCon@{project_ver}",
            "licenseConcluded": project["license"],
            "licenseDeclared": project["license"],
            "copyrightText": "NOASSERTION",
            "comment": project.get("note", ""),
            "checksums": [{"algorithm": "SHA256", "checksumValue": bin_sha}],
            "filesAnalyzed": False,
        }
    ]
    relationships = [
        {
            "spdxElementId": "SPDXRef-DOCUMENT",
            "relationshipType": "DESCRIBES",
            "relatedSpdxElement": "SPDXRef-giiicon-firmware",
        }
    ]
    notices: list[str] = []

    idf = lock["esp_idf"]
    for name in sorted(n for n in desc["build_components"] if n):
        info = desc["build_component_info"].get(name, {})
        comp_dir = Path(info.get("dir", "")).resolve()
        origin = classify(root, idf_path, comp_dir)
        if origin == "giiicon":
            continue  # part of the firmware package itself
        meta = _sbom_yml(comp_dir) or {}
        entry = ledger["components"].get(name)
        if origin == "esp-idf":
            version = str(meta.get("version", idf["version"]))
            location = f"git+{idf['git_url']}@{idf['commit']}"
            if entry is None and meta:
                r.error(
                    f"third-party component {name!r} (has sbom.yml) is missing from "
                    "licenses/ledger.json"
                )
                continue
            entry = entry or ledger["esp_idf_default"]
        elif origin == "managed":
            version = managed_lock.get(name, {}).get("version", "NOASSERTION")
            location = f"https://components.espressif.com/components/{name}"
            if entry is None:
                r.error(f"managed component {name!r} is missing from licenses/ledger.json")
                continue
        else:
            r.error(f"component {name!r} comes from outside the repo and ESP-IDF: {comp_dir}")
            continue
        spdx_id = _spdx_id(f"{origin}-{name}")
        pkg = {
            "name": name,
            "SPDXID": spdx_id,
            "versionInfo": version,
            "downloadLocation": location,
            "licenseConcluded": entry["license"]
            if "NOASSERTION" not in entry["license"]
            else "NOASSERTION",
            "licenseDeclared": entry["license"],
            "copyrightText": entry.get("copyright", "NOASSERTION"),
            "supplier": meta.get("supplier", "Organization: Espressif Systems (Shanghai) CO LTD"),
            "filesAnalyzed": False,
        }
        if meta.get("originator"):
            pkg["originator"] = meta["originator"]
        if entry.get("note"):
            pkg["comment"] = entry["note"]
        packages.append(pkg)
        relationships.append(
            {
                "spdxElementId": "SPDXRef-giiicon-firmware",
                "relationshipType": "CONTAINS",
                "relatedSpdxElement": spdx_id,
            }
        )
        notices.append(f"| {name} | {version} | {entry['license']} | {entry.get('note', '')} |")

    for name, v in sorted(lock.get("vendored", {}).items()):
        if name.startswith("$"):
            continue
        spdx_id = _spdx_id(f"vendored-{name}")
        packages.append(
            {
                "name": name,
                "SPDXID": spdx_id,
                "versionInfo": v["version"],
                "downloadLocation": f"git+{_vendor_url(root, name)}@{v['commit']}",
                "licenseConcluded": v["license"],
                "licenseDeclared": v["license"],
                "copyrightText": "NOASSERTION",
                "filesAnalyzed": False,
                "comment": "vendored into third_party/ unmodified",
            }
        )
        relationships.append(
            {
                "spdxElementId": "SPDXRef-giiicon-firmware",
                "relationshipType": "CONTAINS",
                "relatedSpdxElement": spdx_id,
            }
        )
        notices.append(f"| {name} (vendored) | {v['version']} | {v['license']} | |")

    has_ref = any("LicenseRef-" in p["licenseDeclared"] for p in packages)
    doc: dict[str, Any] = {
        "spdxVersion": "SPDX-2.3",
        "dataLicense": "CC0-1.0",
        "SPDXID": "SPDXRef-DOCUMENT",
        "name": f"giiicon-firmware-{project_ver[:12]}",
        "documentNamespace": f"{NAMESPACE}/{project_ver}/{bin_sha}",
        "creationInfo": {"created": _created(root), "creators": ["Tool: giii-tools-0.1.0"]},
        "packages": packages,
        "relationships": relationships,
    }
    if has_ref:
        doc["hasExtractedLicensingInfos"] = [
            {
                "licenseId": "LicenseRef-FatFs",
                "extractedText": "FatFs license (1-clause BSD style), see ESP-IDF components/fatfs",
            }
        ]
    notice = "\n".join(
        [
            "# Third-party notices",
            "",
            f"GiiiCon firmware `{project_ver}` (app SHA-256 `{bin_sha}`).",
            f"Built with ESP-IDF {idf['version']} (`{idf['commit']}`).",
            "",
            "| Component | Version | License | Note |",
            "|---|---|---|---|",
            *notices,
            "",
            f"GiiiCon itself: {project['license']} — {project.get('note', '')}",
            "",
        ]
    )
    r.note(f"{len(packages) - 1} third-party / ESP-IDF components recorded")
    return r, doc, notice


def write(build_dir: Path, out_dir: Path, root: Path | None = None) -> Report:
    r, doc, notice = generate(build_dir, root)
    if r.ok:
        out_dir.mkdir(parents=True, exist_ok=True)
        (out_dir / "sbom.spdx.json").write_text(json.dumps(doc, indent=2) + "\n")
        (out_dir / "THIRD_PARTY_NOTICES.md").write_text(notice)
        r.note(f"wrote {out_dir / 'sbom.spdx.json'} and THIRD_PARTY_NOTICES.md")
    return r
