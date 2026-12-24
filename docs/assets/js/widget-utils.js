/* Small helpers shared by the page widgets. Load before the widget script. */
(function () {
  "use strict";
  var SVG_NS = "http://www.w3.org/2000/svg";

  window.OnwardWidgets = {
    $: function (id) { return document.getElementById(id); },
    fmt: function (n, digits) {
      return Number(n).toLocaleString(undefined, { maximumFractionDigits: digits === undefined ? 2 : digits });
    },
    clampNum: function (input, min, max, fallback) {
      var v = parseFloat(input.value);
      if (isNaN(v)) v = fallback;
      return Math.min(max, Math.max(min, v));
    },
    svgEl: function (name, attrs, text) {
      var el = document.createElementNS(SVG_NS, name);
      Object.keys(attrs || {}).forEach(function (k) { el.setAttribute(k, attrs[k]); });
      if (text !== undefined) el.textContent = text;
      return el;
    },
    /* Fills a <dl class="widget-output"> from [label, value] pairs. */
    /* Updates the <dl> in place: rebuilds only when the row labels change and writes text only
       when it differs, so widgets that refresh often (the sim sandboxes) do not churn DOM nodes. */
    renderOutput: function (dl, rows) {
      var kids = dl.children, same = kids.length === rows.length * 2;
      for (var i = 0; same && i < rows.length; i++) same = kids[i * 2].textContent === rows[i][0];
      if (!same) {
        dl.textContent = "";
        rows.forEach(function (r) {
          dl.appendChild(document.createElement("dt")).textContent = r[0];
          dl.appendChild(document.createElement("dd")).textContent = r[1];
        });
        return;
      }
      for (var j = 0; j < rows.length; j++) {
        var dd = kids[j * 2 + 1];
        var t = dd.firstChild;
        if (t && t.nodeType === 3 && !t.nextSibling) { if (t.data !== rows[j][1]) t.data = rows[j][1]; }
        else if (dd.textContent !== rows[j][1]) dd.textContent = rows[j][1];
      }
    },
    /* Sets text only when it changed (avoids re-announcing aria-live regions). */
    setText: function (el, text) { if (el.textContent !== text) el.textContent = text; }
  };
})();
