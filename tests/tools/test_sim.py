"""PC simulator contract tests, using the device runtime implementations."""

import struct
import subprocess
from pathlib import Path


from giii_tools.sim import bundle

ROOT = Path(__file__).resolve().parents[2]
SIM = ROOT / "build/host/giii_sim"


def test_bundle_preserves_artifact_and_module_names(tmp_path):
    (tmp_path / "main.lua").write_bytes(b"giii.log('hello')")
    data = bundle(tmp_path)
    assert data[:6] == b"GLB1" + struct.pack("<H", 1)
    assert data[6:15] == b"\x08main.lua"
    assert data[19:] == b"giii.log('hello')"


def test_lua_deterministic_capture_and_replay(tmp_path):
    source = """giii.gfx.clear(0)
local n = math.random(0, 65535)
giii.gfx.fill(0, 0, 20, 20, n)
giii.gfx.present()
giii.log(tostring(n))
giii.on('input', function(event)
  assert(event.t_us == 100 and giii.time.us() == 100)
  giii.gfx.fill(0, 0, 1, 1, 65535)
  giii.gfx.present()
  print('replayed input')
end)
giii.on('tick', function() end)
"""
    (tmp_path / "main.lua").write_text(source)
    artifact = tmp_path / "app.glb"
    artifact.write_bytes(bundle(tmp_path))
    events = tmp_path / "events.txt"
    events.write_text("100 65 4 1 0\n")
    results = []
    for n in (1, 2):
        shot = tmp_path / f"screen{n}.ppm"
        result = subprocess.run(
            [
                str(SIM),
                "lua",
                str(artifact),
                "--frames",
                "2",
                "--seed",
                "42",
                "--screen",
                str(shot),
                "--storage",
                str(tmp_path),
                "--replay",
                str(events),
            ],
            capture_output=True,
            text=True,
        )
        assert result.returncode == 0, result.stderr
        assert "does not guarantee device performance" in result.stderr
        assert shot.read_bytes().startswith(b"P6\n320 240\n255\n")
        assert shot.read_bytes()[15:18] == b"\xff\xff\xff"
        assert "replayed input" in result.stdout
        results.append((result.stdout, shot.read_bytes()))
    assert results[0] == results[1]


def test_lua_fault_returns_failure(tmp_path):
    (tmp_path / "main.lua").write_text("error('simulated failure')")
    artifact = tmp_path / "app.glb"
    artifact.write_bytes(bundle(tmp_path))
    result = subprocess.run(
        [str(SIM), "lua", str(artifact), "--storage", str(tmp_path)],
        capture_output=True,
        text=True,
    )
    assert result.returncode != 0
    assert "simulated failure" in result.stderr


def test_recorded_services_and_persistent_saves(tmp_path):
    (tmp_path / "main.lua").write_text("""
local old = giii.storage.load('slot')
giii.storage.save('slot', 'persistent')
if old then assert(old == 'persistent'); print('restored') end
local audio = assert(giii.audio.open(16000, 1))
assert(giii.audio.write(audio, string.char(1, 0, 2, 0)) == 2)
local mic = assert(giii.audio.mic_open(16000))
assert(giii.audio.mic_read(mic, 8) == string.char(3, 0, 4, 0))
local sensor = assert(giii.sensors.open('accel', 50))
local sample = assert(giii.sensors.read(sensor))
assert(sample.x == 0.5 and sample.t_us == 0)
local camera = assert(giii.camera.open(320, 240, giii.camera.RGB565, 10))
assert(giii.camera.copy(camera, 1, 0, 0, 1, 1, giii.camera.RGB565) == string.char(31, 0))
print('recordings ok')
""")
    artifact = tmp_path / "app.glb"
    artifact.write_bytes(bundle(tmp_path))
    mic = tmp_path / "mic.pcm"
    mic.write_bytes(b"\x03\x00\x04\x00")
    camera = tmp_path / "camera.rgb565"
    camera.write_bytes(b"\x1f\x00" * (320 * 240))
    sensors = tmp_path / "sensors.txt"
    sensors.write_text("0 1 0.5 1 2 0\n")
    audio = tmp_path / "audio.pcm"
    for iteration in range(2):
        result = subprocess.run(
            [
                str(SIM),
                "lua",
                str(artifact),
                "--frames",
                "1",
                "--storage",
                str(tmp_path),
                "--mic",
                str(mic),
                "--camera",
                str(camera),
                "--sensors",
                str(sensors),
                "--permissions",
                "3",
                "--audio",
                str(audio),
            ],
            capture_output=True,
            text=True,
        )
        assert result.returncode == 0, result.stderr
        assert "recordings ok" in result.stdout
        if iteration:
            assert "restored" in result.stdout
        assert audio.read_bytes() == b"\x01\x00\x02\x00"


def test_sim_fault_and_memory_budget(tmp_path):
    (tmp_path / "main.lua").write_text("giii.on('tick', function() end)")
    artifact = tmp_path / "app.glb"
    artifact.write_bytes(bundle(tmp_path))
    for option in (["--memory", "128"], ["--fault-frame", "1"]):
        result = subprocess.run(
            [str(SIM), "lua", str(artifact), "--storage", str(tmp_path), *option],
            capture_output=True,
            text=True,
        )
        assert result.returncode == 1


def test_sim_signed_package(tmp_path):
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
    from giii_tools.cli import main
    from giii_tools.package import Entry, build

    package = tmp_path / "app.giii"
    package.write_bytes(
        build(
            {"runtime": "lua", "entry": "main.lua"},
            [Entry("main.lua", b"print('package artifact')")],
            Ed25519PrivateKey.generate(),
        )
    )
    assert (
        main(
            [
                "sim",
                str(package),
                "--frames",
                "1",
                "--storage",
                str(tmp_path),
                "--profile",
            ]
        )
        == 0
    )
    bad = tmp_path / "bad"
    bad.mkdir()
    (bad / "manifest.json").write_text('{"runtime":"lua","entry":"../main.lua"}')
    assert main(["sim", str(bad)]) == 2


def test_recorded_camera_and_mic_require_permissions(tmp_path):
    (tmp_path / "main.lua").write_text("""
assert(select(2, giii.audio.mic_open(16000)) == 'GIII_ERR_DENIED')
assert(select(2, giii.camera.open(320, 240, giii.camera.RGB565, 10)) == 'GIII_ERR_DENIED')
print('permission checks ok')
""")
    artifact = tmp_path / "app.glb"
    artifact.write_bytes(bundle(tmp_path))
    mic = tmp_path / "mic.pcm"
    mic.write_bytes(b"\x00\x00")
    camera = tmp_path / "camera.rgb565"
    camera.write_bytes(bytes(320 * 240 * 2))
    result = subprocess.run(
        [
            str(SIM),
            "lua",
            str(artifact),
            "--storage",
            str(tmp_path),
            "--permissions",
            "0",
            "--mic",
            str(mic),
            "--camera",
            str(camera),
            "--frames",
            "1",
        ],
        capture_output=True,
        text=True,
    )
    assert result.returncode == 0, result.stderr
    assert "permission checks ok" in result.stdout


def test_device_wasm_artifact_and_runaway_stop(tmp_path):
    artifact = ROOT / "tests/fixtures/wasm/selftest.wasm"
    before = artifact.read_bytes()
    command = [
        str(SIM),
        "wasm",
        str(artifact),
        "--storage",
        str(tmp_path),
        "--frames",
        "1",
    ]
    result = subprocess.run(command, capture_output=True, text=True, timeout=10)
    assert result.returncode == 0, result.stderr
    assert "wasm selftest up" in result.stdout
    replay = tmp_path / "runaway.txt"
    replay.write_text("0 128 0 0 0\n")
    result = subprocess.run(
        command + ["--replay", str(replay)], capture_output=True, text=True, timeout=10
    )
    assert result.returncode == 1
    assert artifact.read_bytes() == before
