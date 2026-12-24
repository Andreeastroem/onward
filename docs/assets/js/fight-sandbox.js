/* Fight sandbox for fight-sandbox.html.
   Runs the real C++ simulation core (assets/js/sim-core.js, built from core/) through its
   C API. This script adds no rules: it builds a world from the inputs, forwards your orders,
   steps the core at 20 Hz and draws what the core reports, interpolating positions between
   ticks the way the game client will interpolate between server snapshots. */
(function () {
  "use strict";

  var WORLD_W = 48, WORLD_H = 32;          // World units shown on the canvas.
  var RADIUS = 0.5, ACQUIRE = 6;           // Fixed for the sandbox (see the page).
  var ORDER = { stop: 0, move: 1, attackMove: 2, attack: 3 };
  var FLASH_MS = 180;

  document.addEventListener("DOMContentLoaded", function () {
    var widget = document.getElementById("sandbox-widget");
    if (!widget || !window.OnwardWidgets || typeof window.OnwardSimCore !== "function") return;
    window.OnwardSimCore().then(function (core) {
      widget.hidden = false;
      init(core);
    });
  });

  function init(core) {
    var U = window.OnwardWidgets, $ = U.$;
    var canvas = $("sandbox-canvas"), ctx = canvas.getContext("2d");
    var out = $("sandbox-output"), statusLine = $("sandbox-status");
    var btnPlay = $("sandbox-play"), speedSel = $("sandbox-speed");
    var TPS = core._onward_ticks_per_second();
    var USTRIDE = core._onward_unit_stride(), HSTRIDE = core._onward_hit_stride();
    var PSTRIDE = core._onward_projectile_stride();
    var version = core.UTF8ToString(core._onward_version());
    $("sandbox-version").textContent = version;

    var world = 0, units = [], byId = {}, prevPos = {}, flashes = [], marker = null;
    var projectiles = [], prevProj = {};
    var selected = {}, playing = false, accumulator = 0, lastFrame = 0, dirty = true, tickStartedAt = 0;
    var firstHitTick = -1, lastDeathTick = -1, armedAttackMove = false, drag = null, outputDue = 0;

    /* ---------- Reading inputs ---------- */
    function side(prefix) {
      var el = function (k) { return $(prefix + "-" + k); };
      return {
        count: Math.round(U.clampNum(el("count"), 1, 120, 12)),
        hp: Math.round(U.clampNum(el("hp"), 1, 100000, 60)),
        damage: Math.round(U.clampNum(el("damage"), 0, 100000, 10)),
        armor: Math.round(U.clampNum(el("armor"), 0, 100000, 2)),
        intervalTicks: Math.max(1, Math.round(U.clampNum(el("interval"), 0.05, 60, 0.75) * TPS)),
        range: U.clampNum(el("range"), 0, 20, 0.3),
        speed: U.clampNum(el("speed"), 0, 20, 6),
        projectileSpeed: U.clampNum(el("projectile"), 0, 200, 0),
        formation: el("formation").value
      };
    }

    function placements(n, formation, x, facing) {
      var pts = [], gap = 1.2, i;
      if (formation === "line") {
        for (i = 0; i < n; i++) pts.push([x, WORLD_H / 2 + (i - (n - 1) / 2) * gap]);
      } else if (formation === "concave") {
        for (i = 0; i < n; i++) {
          var t = (i - (n - 1) / 2) / Math.max(1, (n - 1) / 2);   // -1..1
          var spread = Math.max(gap * n * 0.55, 4);
          pts.push([x + facing * 3 * t * t, WORLD_H / 2 + t * spread]);
        }
      } else { /* block */
        var cols = Math.ceil(Math.sqrt(n));
        for (i = 0; i < n; i++) {
          var c = i % cols, r = Math.floor(i / cols);
          pts.push([x - facing * c * gap, WORLD_H / 2 + (r - (Math.ceil(n / cols) - 1) / 2) * gap]);
        }
      }
      return pts;
    }

    /* ---------- Core calls ---------- */
    var milli = function (v) { return Math.round(v * 1000); };

    function command(order, ids, x, y, target) {
      if (!ids.length) return;
      var ptr = core._malloc(ids.length * 4);
      core.HEAPU32.set(ids, ptr >> 2);
      core._onward_command(world, order, ptr, ids.length, milli(x), milli(y), target || 0);
      core._free(ptr);
    }

    function readUnits() {
      var n = core._onward_unit_count(world), ptr = core._onward_units_view(world) >> 2, H = core.HEAP32;
      units = [];
      byId = {};
      for (var i = 0; i < n; i++) {
        var o = ptr + i * USTRIDE;
        var u = {
          id: H[o], team: H[o + 1], x: H[o + 2] / 1000, y: H[o + 3] / 1000, hp: H[o + 4], maxHp: H[o + 5],
          order: H[o + 6], engaged: H[o + 7], cooldown: H[o + 8], interval: H[o + 9], r: H[o + 10] / 1000,
          firstDamaged: H[o + 11], death: H[o + 12]
        };
        units.push(u);
        byId[u.id] = u;
      }
    }

    function readProjectiles() {
      var n = core._onward_projectile_count(world), ptr = core._onward_projectiles_view(world) >> 2, H = core.HEAP32;
      projectiles = [];
      for (var i = 0; i < n; i++) {
        var o = ptr + i * PSTRIDE;
        projectiles.push({ id: H[o], team: H[o + 1], x: H[o + 2] / 1000, y: H[o + 3] / 1000 });
      }
    }

    function readHits(now) {
      var n = core._onward_hit_count(world), ptr = core._onward_hits_view(world) >> 2, H = core.HEAP32;
      for (var i = 0; i < n; i++) {
        var o = ptr + i * HSTRIDE;
        flashes.push({ a: H[o], t: H[o + 1], ranged: H[o + 3] === 1, at: now });
      }
      if (n > 0 && firstHitTick < 0) firstHitTick = core._onward_tick(world);
    }

    function reset() {
      if (world) core._onward_world_destroy(world);
      world = core._onward_world_create(0);
      core._onward_set_collision_mode(world, Number($("sandbox-collision").value));
      var blue = side("blue"), red = side("red");
      var blueIds = [], redIds = [];
      [[blue, 0, 10, 1, blueIds], [red, 1, WORLD_W - 10, -1, redIds]].forEach(function (s) {
        var st = s[0];
        placements(st.count, st.formation, s[2], s[3]).forEach(function (p) {
          s[4].push(core._onward_add_unit(world, s[1], milli(p[0]), milli(p[1]), st.hp, st.damage, st.armor,
            st.intervalTicks, milli(st.range), milli(ACQUIRE), milli(st.speed), milli(RADIUS),
            milli(st.projectileSpeed)));
        });
      });
      if ($("red-behaviour").value === "attack") command(ORDER.attackMove, redIds, 10, WORLD_H / 2);
      selected = {};
      flashes = [];
      marker = null;
      firstHitTick = -1;
      lastDeathTick = -1;
      accumulator = 0;
      readUnits();
      readProjectiles();
      prevPos = snapshotPositions();
      prevProj = {};
      tickStartedAt = performance.now();
      setPlaying(false);
      renderOutput();
    }

    function snapshotPositions() {
      var p = {};
      units.forEach(function (u) { p[u.id] = [u.x, u.y]; });
      return p;
    }

    function stepOnce(now) {
      dirty = true;
      prevPos = snapshotPositions();
      prevProj = {};
      projectiles.forEach(function (p) { prevProj[p.id] = [p.x, p.y]; });
      core._onward_step(world, 1);
      readUnits();
      readProjectiles();
      readHits(now);
      units.forEach(function (u) { if (u.death > lastDeathTick) lastDeathTick = u.death; });
      tickStartedAt = now;
    }

    /* ---------- Loop ---------- */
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
        while (accumulator >= tickMs && steps < 40) {
          stepOnce(now);
          accumulator -= tickMs;
          steps++;
        }
      }
      // Paused and idle: skip drawing until input arrives or a flash/marker is still fading.
      if (playing || dirty || flashes.length || (marker && now - marker.at < 600)) { draw(now); dirty = false; }
      if (now >= outputDue) { renderOutput(); outputDue = now + 200; }
      requestAnimationFrame(frame);
    }

    /* ---------- Drawing ---------- */
    function colours() {
      var cs = getComputedStyle(document.documentElement);
      var v = function (n) { return cs.getPropertyValue(n).trim(); };
      return { a: v("--team-a"), b: v("--team-b"), fg: v("--fg"), muted: v("--muted"), border: v("--border"),
               bg: v("--bg"), surface: v("--surface"), warn: v("--warn"), ok: v("--ok") };
    }

    function fitCanvas() {
      var dpr = window.devicePixelRatio || 1, w = canvas.clientWidth, h = Math.round(w * WORLD_H / WORLD_W);
      canvas.style.height = h + "px";
      if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) {
        canvas.width = Math.round(w * dpr);
        canvas.height = Math.round(h * dpr);
      }
      return canvas.width / WORLD_W;  // Device pixels per world unit.
    }

    function draw(now) {
      var s = fitCanvas(), C = colours();
      var alpha = playing ? Math.min(1, (now - tickStartedAt) * parseFloat(speedSel.value) * TPS / 1000) : 1;
      var pos = {};
      units.forEach(function (u) {
        var p = prevPos[u.id] || [u.x, u.y];
        pos[u.id] = [p[0] + (u.x - p[0]) * alpha, p[1] + (u.y - p[1]) * alpha];
      });

      ctx.setTransform(1, 0, 0, 1, 0, 0);
      ctx.fillStyle = C.surface;
      ctx.fillRect(0, 0, canvas.width, canvas.height);
      ctx.strokeStyle = C.border;
      ctx.lineWidth = 1;
      for (var g = 0; g <= WORLD_W; g += 4) { line(g * s, 0, g * s, canvas.height); }
      for (g = 0; g <= WORLD_H; g += 4) { line(0, g * s, canvas.width, g * s); }

      // Dead units stay on the field as faint corpses.
      units.forEach(function (u) {
        if (u.hp > 0) return;
        var p = pos[u.id];
        ctx.globalAlpha = 0.25;
        ctx.fillStyle = u.team === 0 ? C.a : C.b;
        circle(p[0] * s, p[1] * s, u.r * s * 0.7, true);
        ctx.globalAlpha = 1;
      });

      if (marker && now - marker.at < 600) {
        ctx.strokeStyle = marker.kind === "attack" ? C.warn : C.ok;
        ctx.lineWidth = 2;
        var mr = (1 - (now - marker.at) / 600) * 0.8 * s + 2;
        circle(marker.x * s, marker.y * s, mr, false);
      }

      // Hit feedback (combat-spec readability Tier 1): a contact line for melee hits, an
      // impact ring where a projectile lands.
      flashes = flashes.filter(function (f) { return now - f.at < FLASH_MS; });
      flashes.forEach(function (f) {
        var a = pos[f.a], t = pos[f.t];
        if (!t || (!a && !f.ranged)) return;
        var k = (now - f.at) / FLASH_MS;
        ctx.globalAlpha = 1 - k;
        ctx.strokeStyle = byId[f.a] && byId[f.a].team === 0 ? C.a : C.b;
        ctx.lineWidth = Math.max(2, s * 0.12);
        if (f.ranged) circle(t[0] * s, t[1] * s, s * (0.6 + 0.5 * k), false);
        else line(a[0] * s, a[1] * s, t[0] * s, t[1] * s);
        ctx.globalAlpha = 1;
      });

      // Projectiles in flight: always visible (no invisible projectiles).
      projectiles.forEach(function (p) {
        var q = prevProj[p.id] || [p.x, p.y];
        var x = (q[0] + (p.x - q[0]) * alpha) * s, y = (q[1] + (p.y - q[1]) * alpha) * s;
        ctx.fillStyle = p.team === 0 ? C.a : C.b;
        ctx.strokeStyle = C.fg;
        ctx.lineWidth = 1;
        circle(x, y, Math.max(2.5, s * 0.16), true);
        circle(x, y, Math.max(2.5, s * 0.16), false);
      });

      units.forEach(function (u) {
        if (u.hp <= 0) return;
        var p = pos[u.id], x = p[0] * s, y = p[1] * s, r = u.r * s;
        ctx.fillStyle = u.team === 0 ? C.a : C.b;
        circle(x, y, r, true);
        if (u.cooldown > 0) {  // Weapon reloading: the arc fills until the next attack is ready.
          ctx.strokeStyle = C.fg;
          ctx.lineWidth = Math.max(1.5, s * 0.08);
          ctx.beginPath();
          ctx.arc(x, y, r * 0.55, -Math.PI / 2, -Math.PI / 2 + 2 * Math.PI * (1 - u.cooldown / u.interval));
          ctx.stroke();
        }
        if (selected[u.id]) {
          ctx.strokeStyle = C.ok;
          ctx.lineWidth = Math.max(2, s * 0.08);
          circle(x, y, r + s * 0.18, false);
        }
        var w = r * 2, frac = u.hp / u.maxHp;
        ctx.fillStyle = C.border;
        ctx.fillRect(x - r, y - r - s * 0.35, w, s * 0.14);
        ctx.fillStyle = frac > 0.5 ? C.ok : C.warn;
        ctx.fillRect(x - r, y - r - s * 0.35, w * frac, s * 0.14);
      });

      if (drag && drag.moved) {
        ctx.strokeStyle = C.ok;
        ctx.lineWidth = 1.5;
        ctx.setLineDash([6, 4]);
        ctx.strokeRect(drag.x0 * s, drag.y0 * s, (drag.x1 - drag.x0) * s, (drag.y1 - drag.y0) * s);
        ctx.setLineDash([]);
      }
      canvas.style.cursor = armedAttackMove ? "crosshair" : "default";
    }

    function line(x0, y0, x1, y1) { ctx.beginPath(); ctx.moveTo(x0, y0); ctx.lineTo(x1, y1); ctx.stroke(); }
    function circle(x, y, r, fill) {
      ctx.beginPath();
      ctx.arc(x, y, Math.max(0.5, r), 0, Math.PI * 2);
      if (fill) ctx.fill(); else ctx.stroke();
    }

    /* ---------- Telemetry ---------- */
    function renderOutput() {
      var tick = core._onward_tick(world);
      var ttks = units.filter(function (u) { return u.death >= 0 && u.firstDamaged >= 0; })
        .map(function (u) { return (u.death - u.firstDamaged) / TPS; });
      var mean = ttks.length ? ttks.reduce(function (a, b) { return a + b; }, 0) / ttks.length : NaN;
      var aAlive = core._onward_team_alive(world, 0), bAlive = core._onward_team_alive(world, 1);
      var fight = firstHitTick < 0 ? "not started"
        : U.fmt(((aAlive && bAlive ? tick : lastDeathTick) - firstHitTick + 1) / TPS) + " s" + (aAlive && bAlive ? " (ongoing)" : "");
      U.renderOutput(out, [
        ["Time", U.fmt(tick / TPS) + " s (tick " + tick + ")"],
        ["Blue alive / HP", aAlive + " / " + core._onward_team_hp(world, 0)],
        ["Red alive / HP", bAlive + " / " + core._onward_team_hp(world, 1)],
        ["Damage dealt (blue / red)", core._onward_team_damage_dealt(world, 0) + " / " + core._onward_team_damage_dealt(world, 1)],
        ["Fight duration", fight],
        ["Mean realized TTK (first damage to death)", isNaN(mean) ? "no deaths yet" : U.fmt(mean) + " s over " + ttks.length + " deaths"],
        ["State hash", core.UTF8ToString(core._onward_state_hash_hex(world))]
      ]);
      var n = Object.keys(selected).length;
      U.setText(statusLine, armedAttackMove ? "Attack-move: left-click a point (Esc cancels)."
        : n ? n + " blue unit" + (n === 1 ? "" : "s") + " selected. Right-click to move or attack, A then click to attack-move, S to stop."
        : "Drag or click to select blue units.");
    }

    /* ---------- Input ---------- */
    function worldPoint(ev) {
      var rect = canvas.getBoundingClientRect();
      return [(ev.clientX - rect.left) / rect.width * WORLD_W, (ev.clientY - rect.top) / rect.height * WORLD_H];
    }
    function unitAt(p, team) {
      var best = null, bestD = Infinity;
      units.forEach(function (u) {
        if (u.hp <= 0 || (team !== undefined && u.team !== team)) return;
        var d = Math.hypot(u.x - p[0], u.y - p[1]);
        if (d <= u.r + 0.25 && d < bestD) { best = u; bestD = d; }
      });
      return best;
    }
    function selectedIds() {
      return Object.keys(selected).map(Number).filter(function (id) { return byId[id] && byId[id].hp > 0; });
    }

    canvas.addEventListener("contextmenu", function (ev) { ev.preventDefault(); });
    canvas.addEventListener("mousedown", function (ev) {
      canvas.focus();
      var p = worldPoint(ev), ids = selectedIds();
      if (ev.button === 2) {
        var enemy = unitAt(p, 1);
        if (enemy) { command(ORDER.attack, ids, 0, 0, enemy.id); marker = { x: enemy.x, y: enemy.y, kind: "attack", at: performance.now() }; }
        else { command(ORDER.move, ids, p[0], p[1]); marker = { x: p[0], y: p[1], kind: "move", at: performance.now() }; }
        armedAttackMove = false;
        return;
      }
      if (ev.button !== 0) return;
      if (armedAttackMove) {
        command(ORDER.attackMove, ids, p[0], p[1]);
        marker = { x: p[0], y: p[1], kind: "attack", at: performance.now() };
        armedAttackMove = false;
        return;
      }
      drag = { x0: p[0], y0: p[1], x1: p[0], y1: p[1], moved: false, additive: ev.shiftKey };
    });
    window.addEventListener("mousemove", function (ev) {
      if (!drag) return;
      var p = worldPoint(ev);
      drag.x1 = p[0]; drag.y1 = p[1];
      if (Math.hypot(drag.x1 - drag.x0, drag.y1 - drag.y0) > 0.3) drag.moved = true;
    });
    window.addEventListener("mouseup", function (ev) {
      if (!drag || ev.button !== 0) return;
      if (!drag.additive) selected = {};
      if (drag.moved) {
        var x0 = Math.min(drag.x0, drag.x1), x1 = Math.max(drag.x0, drag.x1);
        var y0 = Math.min(drag.y0, drag.y1), y1 = Math.max(drag.y0, drag.y1);
        units.forEach(function (u) {
          if (u.team === 0 && u.hp > 0 && u.x >= x0 && u.x <= x1 && u.y >= y0 && u.y <= y1) selected[u.id] = true;
        });
      } else {
        var u = unitAt([drag.x0, drag.y0], 0);
        if (u) selected[u.id] = true;
      }
      drag = null;
      renderOutput();
    });
    canvas.addEventListener("keydown", function (ev) {
      var k = ev.key.toLowerCase();
      if (k === "a" && !ev.metaKey && !ev.ctrlKey) { armedAttackMove = selectedIds().length > 0; }
      else if (k === "a") {
        selected = {};
        units.forEach(function (u) { if (u.team === 0 && u.hp > 0) selected[u.id] = true; });
      } else if (k === "s") { command(ORDER.stop, selectedIds(), 0, 0); armedAttackMove = false; }
      else if (k === "escape") { armedAttackMove = false; }
      else if (k === " ") { setPlaying(!playing); }
      else if (k === ".") { if (!playing) { stepOnce(performance.now()); } }
      else return;
      ev.preventDefault();
      renderOutput();
    });

    btnPlay.addEventListener("click", function () { setPlaying(!playing); canvas.focus(); });
    $("sandbox-step").addEventListener("click", function () { setPlaying(false); stepOnce(performance.now()); renderOutput(); });
    $("sandbox-reset").addEventListener("click", reset);
    $("sandbox-select-all").addEventListener("click", function () {
      selected = {};
      units.forEach(function (u) { if (u.team === 0 && u.hp > 0) selected[u.id] = true; });
      renderOutput();
      canvas.focus();
    });
    document.querySelectorAll("#sandbox-widget .sandbox-setup input, #sandbox-widget .sandbox-setup select")
      .forEach(function (el) { el.addEventListener("change", reset); });
    $("sandbox-collision").addEventListener("change", reset);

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
