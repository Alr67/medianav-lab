// SPDX-License-Identifier: MIT
// Compare the WinCE application's actual BitBlt output to the web build.
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { execFileSync } from "node:child_process";
import { resolve } from "node:path";
import { mkdtempSync, readFileSync, rmSync } from "node:fs";

const taps = [
  [113, 305], [400, 300], // Radio and the third preset
  [450, 430], [120, 300], // Media and play
  [702, 300], [588, 300], // Raise and lower volume
  [680, 430], [230, 300], // Display and day mode
  [100, 300], [230, 300], // Night and day
  [300, 430], [250, 300], // Radio and the second preset
  [100, 430],             // Home
];
const { instance: { exports: lab } } = await WebAssembly.instantiate(readFileSync("build/web/lab.wasm"));
function frame() {
  return new Uint16Array(lab.memory.buffer, lab.web_pixels(), 800 * 480);
}

function nextFrame(tap) {
  if (tap) assert.equal(lab.lab_tap(...tap), 0);
  else lab.lab_reset();
  return frame();
}

const header = Buffer.from("P6\n800 480\n255\n");

// Reference the actual QEMU screen, including scanout and RGB expansion.
function screenDigest(rgb565) {
  const pixels = Buffer.alloc(rgb565.length * 3);
  for (let i = 0, j = 0; i < rgb565.length; ++i) {
    const color = rgb565[i];
    const r = color >> 11, g = (color >> 5) & 63, b = color & 31;
    pixels[j++] = (r << 3) | (r >> 2);
    pixels[j++] = (g << 2) | (g >> 4);
    pixels[j++] = (b << 3) | (b >> 2);
  }
  return createHash("sha256").update(header).update(pixels).digest("hex");
}
if (process.argv[2] === "--reference") {
  console.log(JSON.stringify([null, ...taps].map(tap => ({
    tap, sha256: screenDigest(nextFrame(tap)),
  }))));
  process.exit(0);
}
if (process.argv[2] === "--projection") {
  lab.lab_reset();
  function withPhone(status, keys = 0, playback = 0) {
    lab.lab_set_phone(status, keys, playback);
    return screenDigest(frame());
  }
  // LabPhone in app/lab.h. Keep the empty port distinct from a build without projection.
  const [unplugged, detecting, connecting, ended, interrupted, storage] = [4, 5, 6, 7, 8, 9];
  const states = [unplugged, detecting, connecting, ended, interrupted, storage].map(s => withPhone(s));
  assert.equal(new Set(states).size, states.length);
  const [empty, scanning, home, finished, lost, stick] = states;
  const ready = withPhone(1);
  const navReady = withPhone(1, 8);
  assert.notEqual(navReady, ready);
  assert.equal(withPhone(1, 15), navReady);
  const steps = [[680, 430], [230, 300], [300, 430]].map(tap => ({
    tap, sha256: screenDigest(nextFrame(tap)),
  }));
  const muted = screenDigest(nextFrame([702, 195]));
  assert.equal(lab.lab_volume(), 0);
  assert.equal(screenDigest(nextFrame([702, 195])), steps.at(-1).sha256);
  const waiting = withPhone(2), retry = withPhone(3);
  const connectingRadio = withPhone(connecting), lostRadio = withPhone(interrupted), radio = withPhone(unplugged);
  const preset = screenDigest(nextFrame([400, 300]));
  const lostPreset = withPhone(interrupted), finishedPreset = withPhone(ended), stickPreset = withPhone(storage);
  const connectedPreset = withPhone(1);
  const noKeys = screenDigest(nextFrame([460, 430]));
  assert.equal(withPhone(1, 8), noKeys);
  const nextOnly = withPhone(1, 4), media = withPhone(1, 7);
  const stopped = withPhone(1, 7, 1), playing = withPhone(1, 7, 2), paused = withPhone(1, 7, 3);
  const playingOnly = withPhone(1, 0, 2);
  nextFrame([100, 430]);
  const navDay = withPhone(1, 15, 1);
  const navWaiting = withPhone(2, 15);
  assert.equal(new Set([noKeys, nextOnly, media, stopped, playing, paused, playingOnly]).size, 7);
  console.log(JSON.stringify({ home, empty, scanning, finished, lost, stick, ready, navReady, navDay, navWaiting,
                               steps, muted, waiting, retry, radio, connectingRadio, lostRadio, preset, lostPreset,
                               finishedPreset, stickPreset, connectedPreset,
                               noKeys, nextOnly, media, stopped, playing, paused, playingOnly }));
  process.exit(0);
}
if (process.argv[2] === "--gps") {
  lab.lab_reset();
  lab.web_gps(1, 0); // LAB_GPS_WAITING
  const home = screenDigest(frame());
  const waiting = screenDigest(nextFrame([310, 305]));
  assert.equal(lab.lab_showing_gps(), 1);
  const fixes = Array.from({ length: 60 }, (_, second) => {
    lab.web_gps(2, 43200 + second); // The first minute of QEMU's simulated clock.
    return screenDigest(frame());
  });
  assert.equal(new Set(fixes).size, fixes.length);
  console.log(JSON.stringify({ home, waiting, fixes }));
  process.exit(0);
}
if (process.argv[2] === "--media") {
  lab.lab_reset();
  lab.lab_set_player(1); // LAB_USB_READY
  const screens = { home: screenDigest(frame()) };
  nextFrame([450, 430]);
  for (const [format, x] of [["avi", 580], ["mkv", 700]]) {
    screens[format] = screenDigest(nextFrame([x, 300]));
    lab.lab_set_player(2); // LAB_USB_MISSING
    screens[format + "-missing"] = screenDigest(frame());
  }
  console.log(JSON.stringify(screens));
  process.exit(0);
}

const dir = mkdtempSync("build/compare-");
function run(...events) {
  execFileSync(process.argv[2], [
    "run", "build/medianav.exe", "--cpu", "interp", "--screen", "800x480",
    "--halt-on-unimplemented", ...events, "--message-budget", "90", "--max-frames", "24",
    "--trace-json", dir + "/trace.jsonl",
  ], { stdio: "inherit", timeout: 30000, env: { ...process.env, TMPDIR: resolve(dir) } });
  const calls = readFileSync(dir + "/trace.jsonl", "utf8").trim().split("\n").map(JSON.parse);
  for (const name of ["DestroyWindow", "DeleteDC", "DeleteObject"]) {
    assert(calls.some(c => c.name === name && c.ret && c.status === "ok"), name);
  }
}
try {
  run("--dump-frames-to", dir,
      ...taps.flatMap(([x, y], i) => ["--tap", `${i + 1}:${x},${y}`]),
      "--tap", `${taps.length + 1}:714,46`);

  for (let frame = 0; frame <= taps.length; ++frame) {
    const reference = nextFrame(taps[frame - 1]);
    const ppm = readFileSync(`${dir}/frame_${String(frame).padStart(6, "0")}.ppm`);
    assert.deepEqual(ppm.subarray(0, header.length), header);
    assert.equal(ppm.length, header.length + reference.length * 3);
    for (let i = 0, j = header.length; i < reference.length; ++i, j += 3) {
      const actual = ((ppm[j] & 248) << 8) | ((ppm[j + 1] & 252) << 3) | (ppm[j + 2] >> 3);
      if (actual !== reference[i]) assert.fail(`Frame ${frame} differs at pixel ${i}`);
    }
  }
  run("--key", "1:0x1b");
  console.log(`Matched ${taps.length + 1} RGB565 frames and verified WinCE teardown by touch and Escape.`);
} finally {
  rmSync(dir, { recursive: true, force: true });
}
