// Runs the golden mirror scenario in the committed WASM build (docs/assets/js/sim-core.js)
// and checks it reproduces the native golden hash pinned in tests/test_determinism.cpp.
// Usage: node core/scripts/check-wasm-determinism.mjs
import { createRequire } from "node:module";
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const require = createRequire(import.meta.url);
const OnwardSimCore = require(join(here, "../../docs/assets/js/sim-core.js"));

const testSrc = readFileSync(join(here, "../tests/test_determinism.cpp"), "utf8");
// Each golden line in the test file names a scenario runner; the matching C API loader
// builds the same world in WASM.
const runs = [];
for (const [, perSide, ticks, mode, hex] of testSrc.matchAll(/run_mirror\((\d+), (\d+), CollisionMode::(\w+)\) == 0x([0-9a-f]+)ull/g)) {
  runs.push({ name: `mirror ${perSide}v${perSide}, ${mode}`, load: "_onward_load_mirror_scenario", n: perSide, ticks, mode, hex });
}
for (const [, kind, n, ticks, hex] of testSrc.matchAll(/run_(corner|gather)\((\d+), (\d+)\) == 0x([0-9a-f]+)ull/g)) {
  runs.push({ name: `${kind} ${n} units, Anchored`, load: `_onward_load_${kind}_scenario`, n, ticks, mode: "Anchored", hex });
}
if (runs.length === 0) throw new Error("golden hashes not found in test_determinism.cpp");
const modes = { Soft: 0, Anchored: 1 };

const core = await OnwardSimCore();
console.log(`core     ${core.UTF8ToString(core._onward_version())}`);
let failed = false;
for (const r of runs) {
  const expected = r.hex.padStart(16, "0");
  const w = core._onward_world_create(0);
  core._onward_set_collision_mode(w, modes[r.mode]);
  core[r.load](w, Number(r.n));
  core._onward_step(w, Number(r.ticks));
  const actual = core.UTF8ToString(core._onward_state_hash_hex(w));
  core._onward_world_destroy(w);
  const ok = actual === expected;
  failed ||= !ok;
  console.log(`${r.name}, ${r.ticks} ticks: native ${expected} wasm ${actual} ${ok ? "OK" : "MISMATCH"}`);
}
if (failed) {
  console.error("MISMATCH: WASM and native simulations diverged");
  process.exit(1);
}
console.log("OK: identical");
