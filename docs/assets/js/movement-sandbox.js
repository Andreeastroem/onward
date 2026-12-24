/* Movement sandbox for movement-sandbox.html: navigation, swarms at corners and chokepoints.
   Presets build terrain and a starting group; everything else is the real core via sim-sandbox.js. */
(function () {
  "use strict";
  var W = 48, H = 32;

  function rect(t, x0, y0, x1, y1, v) {
    for (var y = y0; y <= y1; y++) for (var x = x0; x <= x1; x++) if (x >= 0 && y >= 0 && x < W && y < H) t[y * W + x] = v;
  }
  function ellipse(t, cx, cy, rx, ry) {
    for (var y = 0; y < H; y++) for (var x = 0; x < W; x++) {
      var dx = (x + 0.5 - cx) / rx, dy = (y + 0.5 - cy) / ry;
      if (dx * dx + dy * dy <= 1) t[y * W + x] = 1;
    }
  }

  /* Each preset: terrain, where the group starts, and the goal for "Send all to goal". The
     corner preset matches onward::corner_map() used by the native tests and golden hash. */
  var PRESETS = {
    lakes: { start: [5, 16], goal: [43, 16], build: function (t) {
      ellipse(t, 16, 9, 4, 5); ellipse(t, 24, 21, 5, 4.5); ellipse(t, 33, 12, 3.5, 6);
    } },
    corner: { start: [5.7, 25.7], goal: [37, 5], rows: 5, build: function (t) {
      rect(t, 0, 0, W - 1, H - 1, 1); rect(t, 2, 22, 40, 28, 0); rect(t, 34, 2, 40, 28, 0);
    } },
    choke1: { start: [6, 16], goal: [40, 16], build: function (t) {
      rect(t, 24, 0, 24, H - 1, 1); rect(t, 24, 16, 24, 16, 0);
    } },
    choke3: { start: [6, 16], goal: [40, 16], build: function (t) {
      rect(t, 24, 0, 24, H - 1, 1); rect(t, 24, 15, 24, 17, 0);
    } },
    utrap: { start: [8, 16], goal: [42, 16], build: function (t) {
      rect(t, 14, 8, 26, 8, 1); rect(t, 26, 8, 26, 24, 1); rect(t, 14, 24, 26, 24, 1);
    } }
  };

  var order = null;  // { tick, count } of the last group order, for the settle timer.
  var lastSeen = {};  // id -> [x, y, tick] for stuck detection.

  function block(n, cx, cy, cols) {
    var pts = [], gap = 1.1;
    cols = cols || Math.ceil(Math.sqrt(n));
    var rows = Math.ceil(n / cols);
    for (var i = 0; i < n; i++) {
      var c = Math.floor(i / rows), r = i % rows;
      pts.push([cx - (Math.ceil(n / rows) - 1) * gap / 2 + c * gap, cy - (rows - 1) * gap / 2 + r * gap]);
    }
    return pts;
  }

  function preset() { return PRESETS[document.getElementById("move-preset").value] || PRESETS.lakes; }

  window.OnwardSandbox.start({
    width: W, height: H,
    selectedHint: "Right-click to move, A then click to attack-move, S to stop.",
    build: function (api) {
      var U = window.OnwardWidgets, $ = U.$, p = preset();
      api.terrain = new Uint8Array(W * H);
      p.build(api.terrain);
      api.setTerrain();
      var n = Math.round(U.clampNum($("move-count"), 1, 120, 30));
      var speed = U.clampNum($("move-speed"), 0.5, 20, 6);
      block(n, p.start[0], p.start[1], p.rows ? Math.ceil(n / p.rows) : undefined).forEach(function (pt) {
        api.addUnit(0, pt[0], pt[1], { speed: speed, acquire: -100 });
      });
      order = null;
      lastSeen = {};
    },
    bind: function (api, $) {
      $("move-send").addEventListener("click", function () {
        var g = preset().goal, ids = api.units.filter(function (u) { return u.hp > 0; }).map(function (u) { return u.id; });
        api.command(api.ORDER.move, ids, g[0], g[1]);
        api.marker = { x: g[0], y: g[1], kind: "move", at: performance.now() };
        order = { tick: api.tick(), count: ids.length, x: g[0], y: g[1] };
        api.render();
        document.getElementById("sandbox-canvas").focus();
      });
    },
    onMoveOrder: function (api, p, ids) { order = { tick: api.tick(), count: ids.length, x: p[0], y: p[1] }; },
    onTick: function (api) {
      var t = api.tick();
      api.units.forEach(function (u) {
        var s = lastSeen[u.id];
        if (!s || Math.hypot(u.x - s[0], u.y - s[1]) > 0.1 || u.order === 0) lastSeen[u.id] = [u.x, u.y, t];
      });
      if (order && !order.done && !api.units.some(function (u) { return u.order === 1 || u.order === 2; })) {
        order.done = t;
      }
    },
    showWaypoints: function () { return document.getElementById("move-show-waypoints").checked; },
    drawUnderlay: function (api, d) {
      if (!document.getElementById("move-show-field").checked || !order) return;
      var costs = api.fieldCosts(order.x, order.y);
      if (!costs) return;
      var max = 0, i;
      for (i = 0; i < costs.length; i++) if (costs[i] > max) max = costs[i];
      var ctx = d.ctx, s = d.s;
      ctx.fillStyle = d.C.accent;
      for (var y = 0; y < H; y++) for (var x = 0; x < W; x++) {
        var c = costs[y * W + x];
        if (c < 0) continue;
        ctx.globalAlpha = 0.28 * (1 - c / (max || 1));
        ctx.fillRect(Math.floor(x * s), Math.floor(y * s), Math.ceil(s), Math.ceil(s));
      }
      ctx.globalAlpha = 1;
    },
    telemetry: function (api) {
      var U = window.OnwardWidgets, live = api.units.filter(function (u) { return u.hp > 0; });
      var moving = live.filter(function (u) { return u.order === 1 || u.order === 2; });
      var t = api.tick();
      var stuck = moving.filter(function (u) { var s = lastSeen[u.id]; return s && t - s[2] >= 2 * api.TPS; }).length;
      var settle = !order ? "no group order yet"
        : order.done ? U.fmt((order.done - order.tick) / api.TPS) + " s"
        : U.fmt((t - order.tick) / api.TPS) + " s (still moving)";
      // Spread: walking distance (flow-field cost / 10) from the goal to the farthest arrived unit.
      var spread = "-";
      if (order) {
        var costs = api.fieldCosts(order.x, order.y), far = -1;
        live.forEach(function (u) {
          if (!u.arrived || u.order !== 0 || !costs) return;
          var c = costs[Math.floor(u.y) * W + Math.floor(u.x)];
          if (c > far) far = c;
        });
        if (far >= 0) spread = U.fmt(far / 10) + " cells";
      }
      return [
        ["Units arrived", live.filter(function (u) { return u.arrived && u.order === 0; }).length + " of " + live.length],
        ["Spread (walking distance from goal to farthest arrived unit)", spread],
        ["Moving", String(moving.length)],
        ["Stuck (moving, under 0.1 units in the last 2 s)", String(stuck)],
        ["Order to all settled", settle]
      ];
    }
  });
})();
