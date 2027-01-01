# SPDX-License-Identifier: MIT
"""Check both distribution ZIPs and a separate disposable receiver identity."""
import os
import subprocess
import sys
import tempfile
from hashlib import sha256
from pathlib import Path
from zipfile import ZipFile

from private_overlay import certificate, pem, rsa

TOOLS = ("Update.exe", "RestoreLG.exe")


def check_tools():
    """Reject corrupt, mismatched and correctly checksummed but unsafe builds."""
    update, stop = [(Path("build/rt") / name).read_bytes() for name in TOOLS]
    assert all(data[:2] == b"MZ" and data[-32:] == sha256(data[:-32]).digest() for data in (update, stop))
    assert update[-32:] in stop[:-32]
    script = Path("tools/firmware.py").resolve()
    retro = Path(os.environ.get("RETRO", "build/clang-retro-core-linux-x86_64")).resolve()

    def seal(body):
        return body + sha256(body).digest()

    def replace(data, old, new):
        assert len(old) == len(new) and data[:-32].count(old) == 1
        return seal(data[:-32].replace(old, new))

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        (work / "build/rt").mkdir(parents=True)
        executable, client = [work / "build/rt" / name for name in TOOLS]

        def reject(first, second, reason):
            executable.write_bytes(first)
            client.write_bytes(second)
            result = subprocess.run([sys.executable, "-I", script, "installer"], cwd=work, timeout=30,
                                    env=dict(os.environ, RETRO=str(retro)), check=False, capture_output=True)
            assert result.returncode and reason in result.stderr, result.stderr
            assert not (work / "build/medianav-9.1.3.zip").exists()

        reject(update[:-1], stop, b"Incomplete or corrupt")
        reject(update, stop[:-1], b"Incomplete or corrupt")
        reject(update, replace(stop, update[-32:], bytes(32)), b"does not match")
        reject(update, replace(stop, b"\0\0CreateFileW\0", b"\0\0DeleteFileW\0"), b"Unexpected imports")
        # Clear IMAGE_SCN_MEM_NOT_PAGED in the .text section of a disposable copy.
        section = stop.index(b".text\0\0\0")
        body = bytearray(stop[:-32])
        body[section + 39] &= ~8
        reject(update, seal(body), b"section permissions")
        unsafe = replace(update, b"\0\0CreateFileW\0", b"\0\0DeleteFileW\0")
        reject(unsafe, replace(stop, update[-32:], unsafe[-32:]), b"Unexpected imports")
    print("PASS: tool checksums, pairing, paging flags and unexpected API refusals")


def check_kit(kit):
    """Check the exact Full ZIP layout and contents. Return its receiver identity."""
    base = Path(os.environ["STOCK"])
    stock = {path.relative_to(base).as_posix(): path
             for path in (base / "Storage Card").rglob("*") if path.is_file()}
    built = {**{name: Path("build/rt") / name for name in TOOLS}, "Lab/Dashboard.bin": Path("build/rt/installed.exe"),
             "Lab/aausb.dll": Path("build/rt/rtaausb.dll")}
    names = kit.namelist()
    assert len(stock) == 6773 and len(names) == len(set(names))
    assert set(names) == {*stock, *built, "Lab/gal-root.pem", "Lab/unit.pem", "Lab/unit.key"}
    for name, path in {**stock, **built}.items():
        assert kit.read(name) == path.read_bytes(), name
    assert kit.read("Lab/gal-root.pem")
    identity = kit.read("Lab/unit.pem"), kit.read("Lab/unit.key")
    assert all(data and data not in kit.read(name) for data in identity for name in TOOLS)
    return identity


def check_bundles():
    with ZipFile("build/medianav-9.1.3.zip") as updater, ZipFile("private/medianav-9.1.3-full.zip") as full:
        assert updater.namelist() == list(TOOLS)
        assert all(updater.read(name) == full.read(name) for name in TOOLS)
        check_kit(full)
    print("PASS: preview-only update, stock system and lab payload with receiver credentials")


def check(work):
    (work / "build").mkdir()
    for name in ("Makefile", "projection", "platform", "tools", "out", "build/rt", "build/bearssl",
                 "build/libdriver.a", "build/libcoredll.a", "build/clang-retro-core-linux-x86_64", "build/bearssl-0.6"):
        (work / name).symlink_to(Path.cwd() / name)
    dest = work / "private/medianav-9.1.3.zip"
    key = rsa.generate_private_key(65537, 2048)
    cert = certificate(key)
    secret = key.private_bytes(pem.Encoding.PEM, pem.PrivateFormat.PKCS8, pem.NoEncryption())
    keep = ["make", "-o", "overlay", "-o", "build/rt/installed.exe"]
    for name in TOOLS:
        keep.extend(["-o", "build/rt/" + name])

    def run(bundle, success=False):
        env = dict(os.environ, MEDIANAV_UNIT_PEM=bundle.decode(), PYTHON=sys.executable)
        result = subprocess.run([*keep, "release"],
                                cwd=work, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                timeout=120, check=False)
        assert not any(line in result.stdout for line in secret.splitlines()[1:-1])
        assert (result.returncode == 0) == success and b"Traceback" not in result.stdout
        return result.stdout

    for value in ("", (cert + secret).decode()):
        result = subprocess.run([*keep, "bundles"],
                                cwd=work, env=dict(os.environ, MEDIANAV_JVC_TEST_PEM=value, PYTHON=sys.executable),
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30, check=False)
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
        assert check_kit(kit) == (cert, secret)
    assert b"Refusing to overwrite" in run(cert + secret)
    print("PASS: verified release ZIP, receiver credentials, credential-free preview and refusal paths")


if __name__ == "__main__":
    check_tools()
    check_bundles()
    with tempfile.TemporaryDirectory() as directory:
        check(Path(directory))
