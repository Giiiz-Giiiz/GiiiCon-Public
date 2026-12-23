"""Native templates run as a host source rebuild without a device toolchain."""

from giii_tools.cli import main


def test_native_template_rebuild_and_capture(tmp_path):
    project = tmp_path / "native-app"
    screen = tmp_path / "native.ppm"
    assert main(["new", str(project), "--template", "native"]) == 0
    assert main(["sim", str(project), "--frames", "2", "--screen", str(screen)]) == 0
    data = screen.read_bytes()
    assert data.startswith(b"P6\n320 240\n255\n")
    assert len(data) == len(b"P6\n320 240\n255\n") + 320 * 240 * 3
    assert data[-320 * 240 * 3 :] != bytes(320 * 240 * 3)


def test_native_requires_source_not_device_elf(tmp_path):
    project = tmp_path / "native-app"
    assert main(["new", str(project), "--template", "native"]) == 0
    (project / "src/app.c").unlink()
    assert main(["sim", str(project)]) == 2


def test_native_exit_code_is_not_reported_as_success(tmp_path):
    project = tmp_path / "native-app"
    assert main(["new", str(project), "--template", "native"]) == 0
    (project / "src/app.c").write_text(
        '#include "giii_native.h"\n'
        "static int32_t event(const giii_native_event_t *e) {\n"
        "  if(e->type == GIII_NEV_START) giii_exit(1); return 0; }\n"
        "const giii_native_app_t *giii_native_main(void) {\n"
        "  static const giii_native_app_t app = {event}; return &app; }\n"
    )
    assert main(["sim", str(project)]) == 1


def test_native_rejects_unsupported_budget_controls(tmp_path):
    project = tmp_path / "native-app"
    assert main(["new", str(project), "--template", "native"]) == 0
    assert main(["sim", str(project), "--memory", "128"]) == 2
