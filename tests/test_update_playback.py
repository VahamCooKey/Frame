"""Exercise the real Linux player and pre-play notice on an isolated X display."""
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time


def wait_for(description, predicate, timeout=25):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(0.05)
    raise AssertionError(f"Timed out waiting for {description}")


def run(binary, sample, profile):
    env = os.environ.copy()
    for name, folder in (("HOME", "home"), ("XDG_DATA_HOME", "data"), ("XDG_CONFIG_HOME", "config"),
                         ("XDG_CACHE_HOME", "cache"), ("XDG_RUNTIME_DIR", "runtime")):
        directory = profile / folder
        directory.mkdir(mode=0o700)
        env[name] = str(directory)
    env.update(QT_QPA_PLATFORM="xcb", LIBGL_ALWAYS_SOFTWARE="1", QT_XCB_GL_INTEGRATION="xcb_glx")
    processes = []
    config = profile / "config/Frame/Frame.ini"
    config.parent.mkdir()
    state_file = profile / "data/Frame/Frame/updates/v1/ubuntu-amd64/state.json"
    state_file.parent.mkdir(parents=True)
    log = profile / "data/Frame/logs/frame.log"
    members = profile / "data/Frame/Frame/windows"
    files = [profile / f"video {i}.mkv" for i in range(4)]
    for path in files:
        shutil.copyfile(sample, path)
    alias = profile / "local alias.mkv"
    alias.symlink_to(files[0])
    name = "frame_9.0.0_amd64.deb"
    digest = hashlib.sha256(b"test fixture").hexdigest()
    state = {"foundSession": "earlier-session", "checked": int(time.time()), "release": {
        "id": 90, "tag_name": "v9.0.0", "draft": False, "prerelease": False,
        "assets": [{"id": 91, "name": name, "size": 12, "state": "uploaded", "digest": "sha256:" + digest,
                    "browser_download_url": "https://github.com/VahamCooKey/Frame/releases/download/v9.0.0/" + name}]}}

    def prefs(mode, seen=True):
        config.write_text("[settings]\n" + f"interface\\shortcutGuideSeen={'true' if seen else 'false'}\n"
                          + "general\\folderAutoEnqueue=false\n")
        headless = dict(env, QT_QPA_PLATFORM="unavailable", DISPLAY="")
        def installer(*options, check=True):
            return subprocess.run([str(binary), "--installer-updates", *options], env=headless, check=check, timeout=5)
        installer(mode, "weekly")
        installer("keep", "monthly")
        installer("keep", "keep")
        saved = config.read_text()
        assert f"updates\\mode={mode}" in saved and "updates\\frequency=monthly" in saved
        assert "general\\folderAutoEnqueue=false" in saved
        assert installer("automatic", "invalid", check=False).returncode == 2
        assert config.read_text() == saved

    def start(*args):
        proc = subprocess.Popen([str(binary), *map(str, args)], env=env)
        processes.append(proc)
        return proc

    def logs():
        return log.read_text(errors="replace") if log.is_file() else ""

    def loaded(i):
        return f"fileLoaded signal: {files[i]}" in logs()

    def records():
        return [json.loads(p.read_text()) for p in members.glob("*.json")]

    def state_on_disk():
        return json.loads(state_file.read_text())

    def close(proc):
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=5)

    try:
        prefs("offline", seen=False)
        first = start("--paused", "--start", "2.5", "--no-enqueue", "--", alias)
        window = wait_for("the welcome window", lambda: subprocess.run(
            ["xdotool", "search", "--onlyvisible", "--pid", str(first.pid)], env=env,
            capture_output=True, text=True).stdout.strip().splitlines())
        time.sleep(1.5)
        assert first.poll() is None and not loaded(0), "File opened behind the first-run shortcut guide"
        subprocess.run(["xdotool", "windowfocus", "--sync", window[-1], "key", "Return"], env=env, check=True)
        wait_for("the held onboarding file to start", lambda: loaded(0))
        wait_for("the alias to retain the exact start and paused flags", lambda:
                 f"cli-start: '{files[0]}' at 2.500s (exact)" in logs()
                 and re.search(r"first frame presented for generation \d+; paused=1", logs()))
        subprocess.run(["xdotool", "key", "q"], env=env, check=True)
        assert first.wait(timeout=10) == 0
        assert f"aboutToQuit: file={files[0]} pos=2.500" in logs()

        prefs("notify")
        state_file.write_text(json.dumps(state))
        empty = start()
        wait_for("the new empty player", lambda: records() and all(not r["media"] for r in records()))
        assert "offerSession" not in state_on_disk(), "Opening an empty player presented an update"
        handoff = start("--paused", "--no-enqueue", "--", files[1])
        assert handoff.wait(timeout=10) == 0, "The empty player did not accept its first file"
        wait_for("the pre-play offer", lambda: state_on_disk().get("offerSession"))
        reminder = state_on_disk()["snooze"]
        assert time.time() + 86370 < reminder <= time.time() + 86410
        assert not loaded(1), "Requested video started behind the update notice"
        wait_for("ignored offer to release the video", lambda: loaded(1))
        assert state_on_disk()["snooze"] == reminder, "Ignoring a notice moved the reminder deadline"
        assert empty.poll() is None
        # Make the reminder due while the original window still has paused media.
        saved = state_on_disk()
        saved["snooze"] = int(time.time()) - 1
        state_file.write_text(json.dumps(saved))
        second = start("--paused", "--no-enqueue", "--", files[2])
        wait_for("both independent players to hold media", lambda: len(records()) == 2 and all(r["media"] for r in records()))
        wait_for("second video to open", lambda: loaded(2))
        assert empty.poll() is None and second.poll() is None
        assert state_on_disk()["snooze"] == saved["snooze"], "An update interrupted another window's playback"
        close(second)
        close(empty)

        # An install click on a damaged local cache must release the pending
        # video, without launching an installer or fetching a replacement.
        prefs("automatic")
        key = "91-" + digest
        package = state_file.parent / "packages" / key / name
        package.parent.mkdir(parents=True)
        package.write_bytes(b"x" * 12)
        state.update(stagedKey=key, stageSession="previous", cancelledKey=key)
        state_file.write_text(json.dumps(state))
        installer = start("--paused", "--no-enqueue", "--", files[3])
        wait_for("the verified-package offer", lambda: state_on_disk().get("offerSession"))
        window = wait_for("the installer notice window", lambda: subprocess.run(
            ["xdotool", "search", "--onlyvisible", "--pid", str(installer.pid)], env=env,
            capture_output=True, text=True).stdout.strip().splitlines())
        assert not loaded(3)
        subprocess.run(["xdotool", "windowfocus", "--sync", window[-1], "key", "shift+Tab", "Return"],
                       env=env, check=True)
        wait_for("failed verification to discard the damaged installer", lambda: not package.exists())
        wait_for("the held video after failed installation", lambda: loaded(3))
        print("PASS: onboarding hold, local alias seek and pause, empty-window reuse, pre-play timeout, "
              "one-day reminder, two paused windows and failed installer recovery")
    except Exception:
        print(logs()[-7000:], file=sys.stderr)
        raise
    finally:
        for proc in reversed(processes):
            close(proc)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="frame-update-playback-") as root:
        run(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(root))
