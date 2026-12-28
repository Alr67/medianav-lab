# SPDX-License-Identifier: MIT
"""Check both distribution ZIPs and a separate disposable receiver identity."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile

from private_overlay import certificate, pem, rsa, SYSTEM


def check_bundles():
    with ZipFile("build/medianav-9.1.3.zip") as updater, ZipFile("private/medianav-9.1.3-full.zip") as full:
        assert sorted(updater.namelist()) == ["Install.exe", "Restore.exe"]
        assert len(full.namelist()) == len(set(full.namelist())) == 6780
        for name in updater.namelist():
            assert updater.read(name) == full.read(name)
        assert str(SYSTEM / "phone.pin") not in full.namelist()
        for name in ("unit.pem", "unit.key"):
            data = full.read(str(SYSTEM / name))
            assert data and data in updater.read("Install.exe")
            assert data not in updater.read("Restore.exe")
        assert full.read(str(SYSTEM / "AppMain.exe")) == Path("build/rt/installed.exe").read_bytes()
        for path in (Path(os.environ["STOCK"]) / "Storage Card").rglob("*"):
            if path.is_file():
                relative = path.relative_to(os.environ["STOCK"])
                if relative == SYSTEM / "AppMain.exe":
                    relative = SYSTEM / "AppMain.lg"
                assert full.read(str(relative)) == path.read_bytes(), relative
    print("PASS: stock system, identical installers with receiver credentials and clean recovery executable")


def check(work):
    (work / "build").mkdir()
    for name in ("Makefile", "projection", "platform", "tools", "out", "build/rt", "build/bearssl",
                 "build/libdriver.a", "build/libcoredll.a", "build/clang-retro-core-linux-x86_64", "build/bearssl-0.6"):
        (work / name).symlink_to(Path.cwd() / name)
    dest = work / "private/medianav-9.1.3.zip"
    key = rsa.generate_private_key(65537, 2048)
    cert = certificate(key)
    secret = key.private_bytes(pem.Encoding.PEM, pem.PrivateFormat.PKCS8, pem.NoEncryption())

    def run(bundle, success=False):
        env = dict(os.environ, MEDIANAV_UNIT_PEM=bundle.decode(), PYTHON=sys.executable)
        result = subprocess.run(["make", "-o", "overlay", "-o", "build/rt/installed.exe", "release"],
                                cwd=work, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                timeout=120)
        assert not any(line in result.stdout for line in secret.splitlines()[1:-1])
        assert (result.returncode == 0) == success and b"Traceback" not in result.stdout
        return result.stdout

    for value in ("", (cert + secret).decode()):
        result = subprocess.run(["make", "-o", "overlay", "-o", "build/rt/installed.exe", "bundles"],
                                cwd=work, env=dict(os.environ, MEDIANAV_JVC_TEST_PEM=value, PYTHON=sys.executable),
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
        assert result.returncode and (b"pinned RT" if value else b"require MEDIANAV_JVC_TEST_PEM") in result.stdout
        assert not any(line in result.stdout for line in secret.splitlines()[1:-1])
        assert not (work / "private").exists()

    assert b"Release requires" in run(b"")
    assert b"matching RSA" in run(certificate(rsa.generate_private_key(65537, 2048)) + secret)
    assert not dest.exists()
    run(cert + secret, success=True)
    assert not (dest.stat().st_mode & 0o077)
    assert list(dest.parent.iterdir()) == [dest]
    with ZipFile(dest) as kit:
        assert len(kit.namelist()) == len(set(kit.namelist())) == 6780
        assert kit.read(str(SYSTEM / "unit.pem")) == cert
        assert kit.read(str(SYSTEM / "unit.key")) == secret
        assert kit.read(str(SYSTEM / "AppMain.exe")) == Path("build/rt/installed.exe").read_bytes()
        assert kit.read(str(SYSTEM / "AppMain.lg")) == (Path(os.environ["STOCK"]) / SYSTEM / "AppMain.exe").read_bytes()
        assert secret in kit.read("Install.exe") and secret not in kit.read("Restore.exe")
        assert not any(name.lower().endswith("phone.pin") for name in kit.namelist())
    assert b"Refusing to overwrite" in run(cert + secret)
    print("PASS: verified release ZIP, receiver credentials, rollback executable and refusal paths")


if __name__ == "__main__":
    check_bundles()
    with tempfile.TemporaryDirectory() as directory:
        check(Path(directory))
