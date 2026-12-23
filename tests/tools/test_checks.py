import json
from pathlib import Path

from giii_tools import budget, profiles, schema, testreport


def test_schema_examples_and_fixtures(repo: Path) -> None:
    assert schema.check(root=repo).errors == []


def test_schema_rejects_extra_manifest(repo: Path, tmp_path: Path) -> None:
    bad = tmp_path / "bad.json"
    bad.write_text(json.dumps({"manifest_version": 1, "id": "Bad Id", "type": "app"}))
    assert schema.check([bad], root=repo).errors


def test_partition_parsing(repo: Path) -> None:
    parts = budget.app_partitions(repo / "firmware/partitions.csv")
    assert ("ota_0", 0x600000) in parts and ("ota_1", 0x600000) in parts


def _fake_build(tmp: Path, app_bytes: int, diram_used: int) -> Path:
    (tmp / "giiicon.bin").write_bytes(b"\0" * app_bytes)
    (tmp / "project_description.json").write_text(
        json.dumps({"app_bin": "giiicon.bin"})
    )
    (tmp / "size.json").write_text(
        json.dumps({"layout": [{"name": "DIRAM", "used": diram_used, "total": 341760}]})
    )
    return tmp


def test_budget_pass_and_fail(repo: Path, tmp_path: Path) -> None:
    ok, summary = budget.check(_fake_build(tmp_path, 1000, 1000), "release", root=repo)
    assert ok.errors == [] and summary["app_bin_bytes"] == 1000
    limits = json.loads((repo / "firmware/budget.json").read_text())["profiles"][
        "release"
    ]
    bad, _ = budget.check(
        _fake_build(
            tmp_path,
            limits["app_bin_max_bytes"] + 1,
            limits["diram_static_max_bytes"] + 1,
        ),
        "release",
        root=repo,
    )
    assert len(bad.errors) == 2


def _sdkconfig(tmp: Path, profile: str, extra: str = "") -> Path:
    p = tmp / "sdkconfig"
    p.write_text(
        f'CONFIG_GIII_PROFILE_NAME="{profile}"\nCONFIG_APP_REPRODUCIBLE_BUILD=y\n'
        "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y\n# CONFIG_SECURE_BOOT is not set\n"
        + extra
    )
    return p


def test_profile_policy(tmp_path: Path) -> None:
    assert profiles.check(_sdkconfig(tmp_path, "development"), "development").ok
    assert not profiles.check(
        _sdkconfig(tmp_path, "development", "CONFIG_SECURE_BOOT=y\n"), "development"
    ).ok
    assert not profiles.check(
        _sdkconfig(tmp_path, "release", "CONFIG_GIII_MEASURE_ENABLE=y\n"), "release"
    ).ok
    assert not profiles.check(_sdkconfig(tmp_path, "release"), "development").ok
    # release keeps the memory protection and therefore has no native ELF apps (#11)
    memprot = "CONFIG_ESP_SYSTEM_MEMPROT_FEATURE=y\n"
    assert profiles.check(_sdkconfig(tmp_path, "release", memprot), "release").ok
    assert not profiles.check(_sdkconfig(tmp_path, "release"), "release").ok
    assert not profiles.check(
        _sdkconfig(tmp_path, "release", memprot + "CONFIG_GIII_NATIVE_ELF=y\n"),
        "release",
    ).ok
    assert profiles.check(
        _sdkconfig(tmp_path, "development", "CONFIG_GIII_NATIVE_ELF=y\n"), "development"
    ).ok
    # OS updates (#28): release never trusts the development OS key, in any form
    assert not profiles.check(
        _sdkconfig(tmp_path, "release", memprot + "CONFIG_GIII_OTA_TRUST_DEV_KEY=y\n"),
        "release",
    ).ok
    from giii_tools import ostool

    dev = ostool.raw_pub(ostool.dev_key()).hex()
    assert not profiles.check(
        _sdkconfig(
            tmp_path, "release", memprot + f'CONFIG_GIII_OTA_OFFICIAL_KEY="{dev}"\n'
        ),
        "release",
    ).ok
    assert profiles.check(
        _sdkconfig(tmp_path, "development", "CONFIG_GIII_OTA_TRUST_DEV_KEY=y\n"),
        "development",
    ).ok
    assert not profiles.check(
        _sdkconfig(tmp_path, "development").write_text(
            'CONFIG_GIII_PROFILE_NAME="development"\nCONFIG_APP_REPRODUCIBLE_BUILD=y\n'
        )
        and tmp_path / "sdkconfig",
        "development",
    ).ok  # the bootloader's app rollback is required everywhere


def test_report_never_claims_hardware_results(repo: Path, tmp_path: Path) -> None:
    junit = tmp_path / "j.xml"
    junit.write_text('<testsuite><testcase classname="c" name="t"/></testsuite>')
    text, ok = testreport.build([("host", junit)], None, root=repo)
    assert ok
    registry = json.loads((repo / "tests/hardware/registry.json").read_text())
    assert text.count("未実行（実機が必要）") == len(registry["tests"])


def _run(runs: Path, run_id: str, environment: str) -> None:
    run = runs / run_id
    run.mkdir(parents=True)
    doc = {
        "run_id": run_id,
        "environment": environment,
        "conditions": {"covers": ["hw.boot.suite"]},
        "summary": {"verdict": "pass"},
    }
    (run / "results.json").write_text(json.dumps(doc))


def test_report_links_hardware_runs(repo: Path, tmp_path: Path) -> None:
    _run(tmp_path / "runs", "r1", "hardware")
    text, _ = testreport.build([], tmp_path / "runs", root=repo)
    assert "pass (run r1)" in text


def test_report_ignores_qemu_runs(repo: Path, tmp_path: Path) -> None:
    _run(tmp_path / "runs", "q1", "qemu")
    text, _ = testreport.build([], tmp_path / "runs", root=repo)
    assert "run q1" not in text
