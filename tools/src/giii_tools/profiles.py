"""`giii profiles check`: policy checks on the generated sdkconfig of each profile.

Development and hardware-test builds must never burn eFuses or embed production
keys, and release builds must never carry measurement output (#3, ADR-006). Release
builds keep the ESP32-S3 memory protection on, so they have no native ELF apps (#11,
ADR-012) until ADR-006 decides otherwise. Every profile keeps the bootloader's app
rollback (#28); release never trusts the development OS key, whose private half is public.
"""

from __future__ import annotations

from pathlib import Path

from .common import Report

# Options that irreversibly program eFuses or require production keys. They stay
# off in every profile until ADR-006 defines the ownership / recovery policy.
FORBIDDEN_ALL = (
    "CONFIG_SECURE_BOOT",
    "CONFIG_SECURE_FLASH_ENC_ENABLED",
    "CONFIG_SECURE_BOOT_BUILD_SIGNED_BINARIES",
    "CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT",
    "CONFIG_EFUSE_VIRTUAL_KEEP_IN_FLASH",
)
FORBIDDEN_BY_PROFILE = {
    "release": (
        "CONFIG_GIII_MEASURE_ENABLE",
        "CONFIG_GIII_MEASURE_GPIO_MARKER",
        "CONFIG_GIII_NATIVE_ELF",
        "CONFIG_GIII_OTA_TRUST_DEV_KEY",
    ),
    "development": ("CONFIG_GIII_MEASURE_GPIO_MARKER",),
}
REQUIRED_ALL = ("CONFIG_APP_REPRODUCIBLE_BUILD", "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE")
REQUIRED_BY_PROFILE = {"release": ("CONFIG_ESP_SYSTEM_MEMPROT_FEATURE",)}


def parse_sdkconfig(path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    for line in path.read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        key, _, value = line.partition("=")
        values[key] = value
    return values


def check(sdkconfig: Path, profile: str) -> Report:
    r = Report(f"profile:{profile}")
    cfg = parse_sdkconfig(sdkconfig)
    expected = f'"{profile}"'
    if cfg.get("CONFIG_GIII_PROFILE_NAME") != expected:
        r.error(
            f"sdkconfig is for profile {cfg.get('CONFIG_GIII_PROFILE_NAME')}, expected {expected}"
        )
    for key in FORBIDDEN_ALL + FORBIDDEN_BY_PROFILE.get(profile, ()):
        if cfg.get(key) == "y":
            r.error(f"{key}=y is not allowed in the {profile} profile")
    dev_pub = None
    try:
        from .ostool import dev_key, raw_pub

        dev_pub = raw_pub(dev_key()).hex()
    except ImportError:  # pragma: no cover - cryptography is a tools dependency
        pass
    if dev_pub and cfg.get("CONFIG_GIII_OTA_OFFICIAL_KEY", '""').strip('"').lower() == dev_pub:
        r.error("CONFIG_GIII_OTA_OFFICIAL_KEY is the development key, whose private half is public")
    for key in REQUIRED_ALL + REQUIRED_BY_PROFILE.get(profile, ()):
        if cfg.get(key) != "y":
            r.error(f"{key}=y is required")
    return r
