/* Shared canvas sandbox for the movement and gathering pages.
   Runs the real C++ simulation core (assets/js/sim-core.js, built from core/) through its C API.
   This script adds no rules: it builds a world, forwards your orders, steps the core at 20 Hz
   and draws what the core reports, interpolating between ticks the way the game client will
   interpolate between server snapshots. Each page passes a config with its presets, extra
   drawing and telemetry: OnwardSandbox.start({ width, height, build, telemetry, ... }). */
(function () {
  "use strict";

  var ORDER = { stop: 0, move: 1, attackMove: 2, attack: 3, gather: 4 };
  var FLASH_MS = 400;

  window.OnwardSandbox = { start: start, ORDER: ORDER };

  function start(cfg) {
    document.addEventListener("DOMContentLoaded", function () {
      var widget = document.getElementById("sandbox-widget");
      if (!widget || !window.OnwardWidgets || typeof window.OnwardSimCore !== "function") return;
      window.OnwardSimCore().then(function (core) {
        widget.hidden = false;
        run(core, cfg);
      });
    });
  }

  function run(core, cfg) {
    var U = window.OnwardWidgets, $ = U.$;
    var W = cfg.width, H = cfg.height;
    var canvas = $("sandbox-canvas"), ctx = canvas.getContext("2d");
    var out = $("sandbox-output"), statusLine = $("sandbox-status");
    var btnPlay = $("sandbox-play"), speedSel = $("sandbox-speed");
    var TPS = core._onward_ticks_per_second();
    var US = core._onward_unit_stride(), SS = core._onward_site_stride();
    var HS = core._onward_hive_stride(), DS = core._onward_deposit_stride(), PS = core._onward_patch_stride(), LS = core._onward_slot_stride();
    $("sandbox-version").textContent = core.UTF8ToString(core._onward_version());

    var playing = false, accumulator = 0, lastFrame = 0, dirty = true, tickStartedAt = 0, outputDue = 0;
    var prevPos = {}, drag = null, paintDrag = null, armedAttackMove = false;

    /* State and helpers handed to the page config. */
    var api = {
      core: core, ORDER: ORDER, TPS: TPS, W: W, H: H, world: 0,
      units: [], byId: {}, sites: [], patches: [], slots: [], hives: [], flashes: [],
      terrain: new Uint8Array(W * H), selected: {}, marker: null, paint: false,
      milli: function (v) { return Math.round(v * 1000); },
      tick: function () { return core._onward_tick(api.world); },
      command: command, setTerrain: setTerrain, addUnit: addUnit, fieldCosts: fieldCosts,
      selectedIds: selectedIds, reset: reset, render: renderOutput,
      cell: function (x, y) { return (x >= 0 && y >= 0 && x < W && y < H) ? api.terrain[y * W + x] : 1; }
    };

    function command(order, ids, x, y, target) {
      if (!ids.length) return;
      var ptr = core._malloc(ids.length * 4);
      core.HEAPU32.set(ids, ptr >> 2);
      core._onward_command(api.world, order, ptr, ids.length, api.milli(x || 0), api.milli(y || 0), target || 0);
      core._free(ptr);
    }

    function setTerrain() {
      var ptr = core._malloc(W * H);
      core.HEAPU8.set(api.terrain, ptr);
      core._onward_set_terrain(api.world, W, H, ptr);
      core._free(ptr);
      readAll();
    }

    /* Stats default to the placeholder warrior (combat-spec placeholder values). */
    function addUnit(team, x, y, o) {
      o = o || {};
      var m = api.milli;
      var id = core._onward_add_unit(api.world, team, m(x), m(y), o.hp || 60, o.damage === undefined ? 10 : o.damage,
        o.armor === undefined ? 2 : o.armor, o.intervalTicks || 15, m(o.range === undefined ? 0.3 : o.range),
        m(o.acquire === undefined ? 6 : o.acquire), m(o.speed === undefined ? 6 : o.speed), m(0.5), 0);
      if (o.carry !== undefined) core._onward_set_carry_capacity(api.world, id, o.carry);
      return id;
    }

    function fieldCosts(x, y) {
      var ptr = core._onward_flow_field_view(api.world, api.milli(x), api.milli(y));
      if (!ptr) return null;
      return core.HEAP32.slice(ptr >> 2, (ptr >> 2) + W * H);
    }

    function readAll() {
      var Hp = core.HEAP32, n, p, i, o;
      n = core._onward_unit_count(api.world); p = core._onward_units_view(api.world) >> 2;
      api.units = []; api.byId = {};
      for (i = 0; i < n; i++) {
        o = p + i * US;
        var u = {
          id: Hp[o], team: Hp[o + 1], x: Hp[o + 2] / 1000, y: Hp[o + 3] / 1000, hp: Hp[o + 4], maxHp: Hp[o + 5],
          order: Hp[o + 6], engaged: Hp[o + 7], r: Hp[o + 10] / 1000, carried: Hp[o + 13], capacity: Hp[o + 14],
          phase: Hp[o + 15], wx: Hp[o + 16] / 1000, wy: Hp[o + 17] / 1000, arrived: Hp[o + 18] === 1
        };
        api.units.push(u);
        api.byId[u.id] = u;
      }
      n = core._onward_site_count(api.world); p = core._onward_sites_view(api.world) >> 2;
      api.sites = [];
      for (i = 0; i < n; i++) {
        o = p + i * SS;
        api.sites.push({ id: Hp[o], x: Hp[o + 1] / 1000, y: Hp[o + 2] / 1000, r: Hp[o + 3] / 1000, stock: Hp[o + 4],
          reserved: Hp[o + 5], cap: Hp[o + 6], state: Hp[o + 7], progress: Hp[o + 8], interval: Hp[o + 9] });
      }
      n = core._onward_patch_count(api.world); p = core._onward_patches_view(api.world) >> 2;
      api.patches = [];
      for (i = 0; i < n; i++) {
        o = p + i * PS;
        api.patches.push({ site: Hp[o], index: Hp[o + 1], x: Hp[o + 2] / 1000, y: Hp[o + 3] / 1000, r: Hp[o + 4] / 1000,
          stock: Hp[o + 5], reserved: Hp[o + 6], cap: Hp[o + 7] });
      }
      n = core._onward_slot_count(api.world); p = core._onward_slots_view(api.world) >> 2;
      api.slots = [];
      for (i = 0; i < n; i++) {
        o = p + i * LS;
        api.slots.push({ group: Hp[o], x: Hp[o + 1] / 1000, y: Hp[o + 2] / 1000, owner: Hp[o + 3] });
      }
      n = core._onward_hive_count(api.world); p = core._onward_hives_view(api.world) >> 2;
      api.hives = [];
      for (i = 0; i < n; i++) {
        o = p + i * HS;
        api.hives.push({ id: Hp[o], team: Hp[o + 1], x: Hp[o + 2] / 1000, y: Hp[o + 3] / 1000, r: Hp[o + 4] / 1000,
          depositRange: Hp[o + 5] / 1000 });
      }
    }

    function readDeposits(now) {
      var n = core._onward_deposit_count(api.world), p = core._onward_deposits_view(api.world) >> 2, Hp = core.HEAP32;
      for (var i = 0; i < n; i++) {
        var o = p + i * DS, hive = null;
        api.hives.forEach(function (h) { if (h.id === Hp[o + 1]) hive = h; });
        if (hive) api.flashes.push({ x: hive.x, y: hive.y, r: hive.r, amount: Hp[o + 2], at: now });
      }
    }

    function snapshot() {
      var p = {};
      api.units.forEach(function (u) { p[u.id] = [u.x, u.y]; });
      return p;
    }

    function reset() {
      if (api.world) core._onward_world_destroy(api.world);
      api.world = core._onward_world_create(0);
      var coll = $("sandbox-collision");
      if (coll) core._onward_set_collision_mode(api.world, Number(coll.value));
      api.selected = {}; api.flashes = []; api.marker = null; accumulator = 0;
      cfg.build(api);
      readAll();
      prevPos = snapshot();
      tickStartedAt = performance.now();
      setPlaying(false);
      renderOutput();
    }

    function stepOnce(now) {
      dirty = true;
      prevPos = snapshot();
      core._onward_step(api.world, 1);
      readAll();
      readDeposits(now);
      if (cfg.onTick) cfg.onTick(api);
      tickStartedAt = now;
    }

    function setPlaying(p) {
      playing = p;
      btnPlay.textContent = p ? "Pause" : "Play";
      btnPlay.setAttribute("aria-pressed", p ? "true" : "false");
    }

    function frame(now) {
      var dt = Math.min(250, now - (lastFrame || now));
      lastFrame = now;
      if (playing) {
        accumulator += dt * parseFloat(speedSel.value);
        var tickMs = 1000 / TPS, steps = 0;
        while (accumulator >= tickMs && steps < 80) { stepOnce(now); accumulator -= tickMs; steps++; }
      }
      // Paused and idle: skip drawing until input arrives or a flash/marker is still fading.
      if (playing || dirty || api.flashes.length || (api.marker && now - api.marker.at < 600)) { draw(now); dirty = false; }
      if (now >= outputDue) { renderOutput(); outputDue = now + 200; }
      requestAnimationFrame(frame);
    }

    /* ---------- Drawing ---------- */
    function colours() {
      var cs = getComputedStyle(document.documentElement);
      var v = function (n) { return cs.getPropertyValue(n).trim(); };
      return { a: v("--team-a"), b: v("--team-b"), fg: v("--fg"), muted: v("--muted"), border: v("--border"),
        surface: v("--surface"), warn: v("--warn"), ok: v("--ok"), accent: v("--accent"),
        blocked: v("--terrain-blocked"), biomass: v("--biomass") };
    }

    function fitCanvas() {
      var dpr = window.devicePixelRatio || 1, w = canvas.clientWidth, h = Math.round(w * H / W);
      canvas.style.height = h + "px";
      if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) {
        canvas.width = Math.round(w * dpr);
        canvas.height = Math.round(h * dpr);
      }
      return canvas.width / W;
    }

    function line(x0, y0, x1, y1) { ctx.beginPath(); ctx.moveTo(x0, y0); ctx.lineTo(x1, y1); ctx.stroke(); }
    function circle(x, y, r, fill) {
      ctx.beginPath();
      ctx.arc(x, y, Math.max(0.5, r), 0, Math.PI * 2);
      if (fill) ctx.fill(); else ctx.stroke();
    }

    function draw(now) {
      var s = fitCanvas(), C = colours(), x, y;
      var alpha = playing ? Math.min(1, (now - tickStartedAt) * parseFloat(speedSel.value) * TPS / 1000) : 1;
      var pos = {};
      api.units.forEach(function (u) {
        var p = prevPos[u.id] || [u.x, u.y];
        pos[u.id] = [p[0] + (u.x - p[0]) * alpha, p[1] + (u.y - p[1]) * alpha];
      });
      var draw2d = { ctx: ctx, s: s, C: C, pos: pos, line: line, circle: circle };

      ctx.setTransform(1, 0, 0, 1, 0, 0);
      ctx.fillStyle = C.surface;
      ctx.fillRect(0, 0, canvas.width, canvas.height);
      ctx.strokeStyle = C.border;
      ctx.lineWidth = 1;
      for (x = 0; x <= W; x += 4) line(x * s, 0, x * s, canvas.height);
      for (y = 0; y <= H; y += 4) line(0, y * s, canvas.width, y * s);

      // Impassable terrain (water, rock). One cell is one world unit.
      ctx.fillStyle = C.blocked;
      for (y = 0; y < H; y++) for (x = 0; x < W; x++) {
        if (api.terrain[y * W + x]) ctx.fillRect(Math.floor(x * s), Math.floor(y * s), Math.ceil(s), Math.ceil(s));
      }

      if (cfg.drawUnderlay) cfg.drawUnderlay(api, draw2d);

      // Regenerative sites: ring colour shows the state, the fill shows stock, the arc the pulse timer.
      // Sites: the field (standing in it holds the site) with its patches, each shaded by stock.
      // Outline: green producing, amber shared by several teams, biomass full, dashed unheld.
      api.sites.forEach(function (st) {
        var cx = st.x * s, cy = st.y * s, r = st.r * s;
        ctx.globalAlpha = 0.08;
        ctx.fillStyle = C.biomass;
        circle(cx, cy, r, true);
        ctx.globalAlpha = 1;
        ctx.strokeStyle = st.state === 1 ? C.ok : st.state === 2 ? C.warn : st.state === 3 ? C.biomass : C.muted;
        ctx.lineWidth = Math.max(2, s * 0.1);
        if (st.state === 0) ctx.setLineDash([5, 4]);
        circle(cx, cy, r, false);
        ctx.setLineDash([]);
        if (st.state === 1 || st.state === 2) {
          ctx.beginPath();
          ctx.arc(cx, cy, r + s * 0.3, -Math.PI / 2, -Math.PI / 2 + 2 * Math.PI * st.progress / st.interval);
          ctx.stroke();
        }
      });
      ctx.textAlign = "center";
      ctx.textBaseline = "middle";
      api.patches.forEach(function (pt) {
        var cx = pt.x * s, cy = pt.y * s;
        ctx.globalAlpha = 0.2 + 0.6 * (pt.cap ? pt.stock / pt.cap : 0);
        ctx.fillStyle = C.biomass;
        circle(cx, cy, pt.r * s, true);
        ctx.globalAlpha = 1;
        ctx.strokeStyle = C.biomass;
        ctx.lineWidth = 1;
        circle(cx, cy, pt.r * s, false);
        ctx.fillStyle = C.fg;
        ctx.font = Math.max(9, Math.round(s * Math.min(0.7, pt.r * 0.8))) + "px system-ui, sans-serif";
        ctx.fillText(String(pt.stock), cx, cy);
      });

      // Hives: the footprint blocks movement; the dashed ring is the deposit range.
      api.hives.forEach(function (h) {
        var cx = h.x * s, cy = h.y * s, col = h.team === 0 ? C.a : C.b;
        ctx.globalAlpha = 0.35;
        ctx.fillStyle = col;
        circle(cx, cy, h.r * s, true);
        ctx.globalAlpha = 1;
        ctx.strokeStyle = col;
        ctx.lineWidth = Math.max(2, s * 0.12);
        circle(cx, cy, h.r * s, false);
        ctx.setLineDash([3, 4]);
        ctx.lineWidth = 1;
        circle(cx, cy, (h.r + h.depositRange) * s, false);
        ctx.setLineDash([]);
        ctx.fillStyle = C.fg;
        ctx.font = Math.max(10, Math.round(s * 0.6)) + "px system-ui, sans-serif";
        ctx.textAlign = "center";
        ctx.textBaseline = "middle";
        ctx.fillText("Hive", cx, cy);
      });

      // Deposit feedback: a ring grows from the hive and the amount floats up.
      api.flashes = api.flashes.filter(function (f) { return now - f.at < FLASH_MS; });
      api.flashes.forEach(function (f) {
        var k = (now - f.at) / FLASH_MS;
        ctx.globalAlpha = 1 - k;
        ctx.strokeStyle = C.biomass;
        ctx.lineWidth = Math.max(2, s * 0.1);
        circle(f.x * s, f.y * s, (f.r + 0.3 + k) * s, false);
        ctx.fillStyle = C.fg;
        ctx.fillText("+" + f.amount, f.x * s, (f.y - f.r - 0.6 - k) * s);
        ctx.globalAlpha = 1;
      });

      if (api.marker && now - api.marker.at < 600) {
        ctx.strokeStyle = api.marker.kind === "attack" ? C.warn : C.ok;
        ctx.lineWidth = 2;
        circle(api.marker.x * s, api.marker.y * s, (1 - (now - api.marker.at) / 600) * 0.8 * s + 2, false);
      }

      var showWaypoints = cfg.showWaypoints && cfg.showWaypoints();
      if (showWaypoints && api.slots) {  // Arrival spots (N4): dashed when free, solid when claimed.
        ctx.strokeStyle = C.muted;
        ctx.lineWidth = 1;
        api.slots.forEach(function (sl) {
          ctx.setLineDash(sl.owner ? [] : [3, 3]);
          circle(sl.x * s, sl.y * s, 0.5 * s, false);
        });
        ctx.setLineDash([]);
      }
      api.units.forEach(function (u) {
        if (u.hp <= 0) return;
        var p = pos[u.id], ux = p[0] * s, uy = p[1] * s, r = u.r * s;
        if (showWaypoints && (u.wx !== u.x || u.wy !== u.y)) {
          ctx.strokeStyle = C.muted;
          ctx.lineWidth = 1;
          line(ux, uy, u.wx * s, u.wy * s);
        }
        ctx.fillStyle = u.team === 0 ? C.a : C.b;
        circle(ux, uy, r, true);
        if (u.carried > 0) {  // Loaded carriers are visibly loaded (economy-design visibility rules).
          ctx.fillStyle = C.biomass;
          ctx.strokeStyle = C.fg;
          ctx.lineWidth = 1;
          circle(ux, uy, r * 0.5, true);
          circle(ux, uy, r * 0.5, false);
        }
        if (api.selected[u.id]) {
          ctx.strokeStyle = C.ok;
          ctx.lineWidth = Math.max(2, s * 0.08);
          circle(ux, uy, r + s * 0.18, false);
        }
      });

      if (drag && drag.moved) {
        ctx.strokeStyle = C.ok;
        ctx.lineWidth = 1.5;
        ctx.setLineDash([6, 4]);
        ctx.strokeRect(drag.x0 * s, drag.y0 * s, (drag.x1 - drag.x0) * s, (drag.y1 - drag.y0) * s);
        ctx.setLineDash([]);
      }
      canvas.style.cursor = api.paint ? "cell" : armedAttackMove ? "crosshair" : "default";
    }

    /* ---------- Telemetry ---------- */
    function renderOutput() {
      var rows = [["Time", U.fmt(api.tick() / TPS) + " s (tick " + api.tick() + ")"]];
      rows = rows.concat(cfg.telemetry(api));
      rows.push(["State hash", core.UTF8ToString(core._onward_state_hash_hex(api.world))]);
      U.renderOutput(out, rows);
      var n = selectedIds().length;
      U.setText(statusLine, api.paint ? "Painting terrain: left-drag adds water, right-drag clears it."
        : armedAttackMove ? "Attack-move: left-click a point (Esc cancels)."
        : n ? n + " unit" + (n === 1 ? "" : "s") + " selected. " + (cfg.selectedHint || "Right-click to move, S to stop.")
        : "Drag or click to select blue units.");
    }

    /* ---------- Input ---------- */
    function worldPoint(ev) {
      var rect = canvas.getBoundingClientRect();
      return [(ev.clientX - rect.left) / rect.width * W, (ev.clientY - rect.top) / rect.height * H];
    }
    function unitAt(p, team) {
      var best = null, bestD = Infinity;
      api.units.forEach(function (u) {
        if (u.hp <= 0 || (team !== undefined && u.team !== team)) return;
        var d = Math.hypot(u.x - p[0], u.y - p[1]);
        if (d <= u.r + 0.25 && d < bestD) { best = u; bestD = d; }
      });
      return best;
    }
    function selectedIds() {
      return Object.keys(api.selected).map(Number).filter(function (id) { return api.byId[id] && api.byId[id].hp > 0; });
    }
    function paintAt(p, value) {
      var cx = Math.floor(p[0]), cy = Math.floor(p[1]);
      if (cx < 0 || cy < 0 || cx >= W || cy >= H || api.terrain[cy * W + cx] === value) return;
      api.terrain[cy * W + cx] = value;
      setTerrain();
    }

    canvas.addEventListener("contextmenu", function (ev) { ev.preventDefault(); });
    canvas.addEventListener("mousedown", function (ev) {
      canvas.focus();
      var p = worldPoint(ev), ids = selectedIds();
      if (api.paint) {
        paintDrag = { value: ev.button === 2 ? 0 : 1 };
        paintAt(p, paintDrag.value);
        return;
      }
      if (ev.button === 2) {
        armedAttackMove = false;
        if (cfg.onRightClick && cfg.onRightClick(api, p, ids)) return;
        var enemy = unitAt(p, 1);
        if (enemy) { command(ORDER.attack, ids, 0, 0, enemy.id); api.marker = { x: enemy.x, y: enemy.y, kind: "attack", at: performance.now() }; }
        else {
          command(ORDER.move, ids, p[0], p[1]);
          api.marker = { x: p[0], y: p[1], kind: "move", at: performance.now() };
          if (cfg.onMoveOrder) cfg.onMoveOrder(api, p, ids);
        }
        return;
      }
      if (ev.button !== 0) return;
      if (armedAttackMove) {
        command(ORDER.attackMove, ids, p[0], p[1]);
        api.marker = { x: p[0], y: p[1], kind: "attack", at: performance.now() };
        if (cfg.onMoveOrder) cfg.onMoveOrder(api, p, ids);
        armedAttackMove = false;
        return;
      }
      drag = { x0: p[0], y0: p[1], x1: p[0], y1: p[1], moved: false, additive: ev.shiftKey };
    });
    window.addEventListener("mousemove", function (ev) {
      if (paintDrag) { paintAt(worldPoint(ev), paintDrag.value); return; }
      if (!drag) return;
      var p = worldPoint(ev);
      drag.x1 = p[0]; drag.y1 = p[1];
      if (Math.hypot(drag.x1 - drag.x0, drag.y1 - drag.y0) > 0.3) drag.moved = true;
    });
    window.addEventListener("mouseup", function (ev) {
      if (paintDrag) { paintDrag = null; return; }
      if (!drag || ev.button !== 0) return;
      if (!drag.additive) api.selected = {};
      if (drag.moved) {
        var x0 = Math.min(drag.x0, drag.x1), x1 = Math.max(drag.x0, drag.x1);
        var y0 = Math.min(drag.y0, drag.y1), y1 = Math.max(drag.y0, drag.y1);
        api.units.forEach(function (u) {
          if (u.team === 0 && u.hp > 0 && u.x >= x0 && u.x <= x1 && u.y >= y0 && u.y <= y1) api.selected[u.id] = true;
        });
      } else {
        var u = unitAt([drag.x0, drag.y0], 0);
        if (u) api.selected[u.id] = true;
      }
      drag = null;
      renderOutput();
    });
    function selectAll() {
      api.selected = {};
      api.units.forEach(function (u) { if (u.team === 0 && u.hp > 0) api.selected[u.id] = true; });
    }
    canvas.addEventListener("keydown", function (ev) {
      var k = ev.key.toLowerCase();
      if (k === "a" && !ev.metaKey && !ev.ctrlKey) { armedAttackMove = selectedIds().length > 0; }
      else if (k === "a") { selectAll(); }
      else if (k === "s") { command(ORDER.stop, selectedIds(), 0, 0); armedAttackMove = false; }
      else if (k === "escape") { armedAttackMove = false; }
      else if (k === " ") { setPlaying(!playing); }
      else if (k === ".") { if (!playing) stepOnce(performance.now()); }
      else return;
      ev.preventDefault();
      renderOutput();
    });

    btnPlay.addEventListener("click", function () { setPlaying(!playing); canvas.focus(); });
    $("sandbox-step").addEventListener("click", function () { setPlaying(false); stepOnce(performance.now()); renderOutput(); });
    $("sandbox-reset").addEventListener("click", reset);
    $("sandbox-select-all").addEventListener("click", function () { selectAll(); renderOutput(); canvas.focus(); });
    var paintBtn = $("sandbox-paint");
    if (paintBtn) paintBtn.addEventListener("click", function () {
      api.paint = !api.paint;
      paintBtn.setAttribute("aria-pressed", api.paint ? "true" : "false");
      renderOutput();
      canvas.focus();
    });
    document.querySelectorAll("#sandbox-widget .sandbox-setup input, #sandbox-widget .sandbox-setup select")
      .forEach(function (el) { el.addEventListener("change", reset); });
    if ($("sandbox-collision")) $("sandbox-collision").addEventListener("change", reset);
    if (cfg.bind) cfg.bind(api, $);

    // Any input, theme switch or resize may change what is on screen: redraw on the next frame.
    ["pointerdown", "pointermove", "pointerup", "keydown", "click", "change", "input", "resize"].forEach(function (t) {
      window.addEventListener(t, function () { dirty = true; }, true);
    });
    new MutationObserver(function () { dirty = true; }).observe(document.documentElement, { attributes: true });
    if (window.matchMedia) window.matchMedia("(prefers-color-scheme: dark)").addEventListener("change", function () { dirty = true; });

    reset();
    requestAnimationFrame(frame);
  }
})();
