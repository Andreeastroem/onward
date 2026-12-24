/* Gathering sandbox for gathering-sandbox.html: a regenerative site, a hive, and workers looping
   between them. Presets build terrain; everything else is the real core via sim-sandbox.js. */
(function () {
  "use strict";
  var W = 48, H = 32;
  var PHASE = { none: 0, toSite: 1, picking: 2, toHive: 3 };

  function rect(t, x0, y0, x1, y1, v) {
    for (var y = y0; y <= y1; y++) for (var x = x0; x <= x1; x++) if (x >= 0 && y >= 0 && x < W && y < H) t[y * W + x] = v;
  }

  /* The river preset matches onward::river_map() and load_gather_scenario() used by the native
     tests and golden hash. */
  var PRESETS = {
    river: { hive: [6, 16], site: [40, 16], redHive: [44, 28], build: function (t) {
      rect(t, 22, 0, 25, H - 1, 1); rect(t, 22, 5, 25, 8, 0); rect(t, 22, 23, 25, 26, 0);
    } },
    open: { hive: [6, 16], site: [40, 16], redHive: [44, 28], build: function () {} },
    corner: { hive: [6, 7], site: [40, 7], redHive: [44, 28], build: function (t) {
      rect(t, 14, 0, 33, 21, 1);
    } }
  };

  function preset() { return PRESETS[document.getElementById("gather-preset").value] || PRESETS.river; }

  window.OnwardSandbox.start({
    width: W, height: H,
    selectedHint: "Right-click the site to gather, right-click ground to move, S to stop.",
    build: function (api) {
      var U = window.OnwardWidgets, $ = U.$, p = preset(), m = api.milli, core = api.core;
      api.terrain = new Uint8Array(W * H);
      p.build(api.terrain);
      api.setTerrain();
      core._onward_add_hive(api.world, 0, m(p.hive[0]), m(p.hive[1]), m(2));
      var fieldR = 3;
      var siteId = core._onward_add_site(api.world, m(p.site[0]), m(p.site[1]), m(fieldR),
        Math.max(1, Math.round(U.clampNum($("gather-interval"), 0.05, 600, 2) * api.TPS)),
        Math.round(U.clampNum($("gather-amount"), 0, 100000, 10)),
        Math.round(U.clampNum($("gather-cap"), 0, 100000, 60)),
        Math.round(U.clampNum($("gather-stock"), 0, 100000, 0)));
      // The field's patches: one in the centre, or a ring 1.5 units from the centre (the river
      // preset's 4 patches then sit where load_gather_scenario puts them, rounded to 1/1000).
      var np = Math.round(U.clampNum($("gather-patches"), 1, 8, 4));
      if (np > 1) {
        for (var k = 0; k < np; k++) {
          var a = -3 * Math.PI / 4 + 2 * Math.PI * k / np, d = 1.5 * Math.SQRT2;
          core._onward_add_patch(api.world, siteId, m(p.site[0] + d * Math.cos(a)), m(p.site[1] + d * Math.sin(a)), m(0.75));
        }
      } else {
        core._onward_add_patch(api.world, siteId, m(p.site[0]), m(p.site[1]), m(0.75));
      }
      var n = Math.round(U.clampNum($("gather-count"), 0, 120, 8));
      var carry = Math.round(U.clampNum($("gather-carry"), 0, 1000, 5));
      var speed = U.clampNum($("gather-speed"), 0.5, 20, 6);
      var ids = [];
      for (var i = 0; i < n; i++) {
        ids.push(api.addUnit(0, p.hive[0] + 4 + 1.1 * Math.floor(i / 8), p.hive[1] - 3.85 + 1.1 * (i % 8),
          { speed: speed, carry: carry, acquire: 6 }));
      }
      api.command(api.ORDER.gather, ids, 0, 0, siteId);
      if ($("gather-red").checked) {  // G1: Red workers with their own hive draw from the same field.
        core._onward_add_hive(api.world, 1, m(p.redHive[0]), m(p.redHive[1]), m(2));
        var red = [];
        for (var j = 0; j < n; j++) {
          red.push(api.addUnit(1, p.redHive[0] - 4 - 1.1 * Math.floor(j / 8), p.redHive[1] - 3.85 + 1.1 * (j % 8),
            { speed: speed, carry: carry, acquire: 6 }));
        }
        api.command(api.ORDER.gather, red, 0, 0, siteId);
      }
    },
    onRightClick: function (api, p, ids) {
      var site = null;
      api.sites.forEach(function (s) { if (Math.hypot(s.x - p[0], s.y - p[1]) <= s.r) site = s; });
      if (!site) return false;
      api.command(api.ORDER.gather, ids, 0, 0, site.id);
      api.marker = { x: site.x, y: site.y, kind: "move", at: performance.now() };
      return true;
    },
    telemetry: function (api) {
      var U = window.OnwardWidgets, core = api.core, w = api.world, t = api.tick();
      var credited = core._onward_team_credited(w, 0), redCredited = core._onward_team_credited(w, 1);
      var trips = core._onward_team_round_trips(w, 0);
      var site = api.sites[0];
      var states = ["unoccupied", "producing", "shared (producing, teams compete)", "full"];
      var count = function (ph) { return api.units.filter(function (u) { return u.team === 0 && u.hp > 0 && u.order === 4 && u.phase === ph; }).length; };
      return [
        ["Credited biomass (at the hive)", String(credited) + (api.hives.length > 1 ? " (Red " + redCredited + ")" : "")],
        ["In transit (carried, not credited)", String(core._onward_team_in_transit(w, 0))],
        ["Income", t ? U.fmt(credited / (t / api.TPS) * 60, 1) + " per minute" : "-"],
        ["Deposits", String(core._onward_team_deposits(w, 0))],
        ["Mean round trip", trips ? U.fmt(core._onward_team_round_trip_ticks(w, 0) / trips / api.TPS) + " s over " + trips + " trips" : "no full trip yet"],
        ["Site stock", site ? site.stock + " of " + site.cap + (site.reserved ? " (" + site.reserved + " reserved)" : "") + ", " + states[site.state] : "-"],
        ["Patches (stock)", api.patches.map(function (pt) { return pt.stock + (pt.reserved ? "+" + pt.reserved + "r" : ""); }).join(" / ")],
        ["Workers alive (Blue / Red)", api.units.filter(function (u) { return u.team === 0 && u.hp > 0; }).length + " / " +
          api.units.filter(function (u) { return u.team === 1 && u.hp > 0; }).length],
        ["Workers fighting", String(api.units.filter(function (u) { return u.hp > 0 && u.engaged > 0; }).length)],
        ["Workers to site / picking up / to hive", count(PHASE.toSite) + " / " + count(PHASE.picking) + " / " + count(PHASE.toHive)]
      ];
    }
  });
})();
