/* The players online: status.json (the last count) and history.json (the counts of the last weeks), which
   .github/workflows/online-status.yml puts on the status branch (scripts/mp_status.py): counts alone, no address and no
   name. GitHub starts that job a few times a day, whatever its schedule says, so the last count is often hours old. */
(function () {
  "use strict";
  var FROM = "https://raw.githubusercontent.com/rigaz29/Ascension-R/status/";
  var FRESH = 180;          /* minutes a count is "now" for: afterwards it is the last one */
  var BLOCK = 3;            /* hours to a column: there are too few counts for one an hour */
  var LEAST = 3;            /* counts a column needs */
  var NEAR = 0.85;          /* of the best column: the ones beside it that are as good, with so few counts */
  function byId(id) { return document.getElementById(id); }
  function read(name) {
    return fetch(FROM + name, { cache: "no-store" }).then(function (r) {
      if (!r.ok) throw new Error(name + " " + r.status);
      return r.json();
    });
  }
  function make(tag, cls, text) {
    var e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
  }
  function many(n, word) { return n + " " + word + (n === 1 ? "" : "s"); }
  function ago(mins) {
    if (mins < 1) return "just now";
    if (mins < 90) return many(mins, "minute") + " ago";
    if (mins < 36 * 60) return many(Math.round(mins / 60), "hour") + " ago";
    return many(Math.round(mins / 1440), "day") + " ago";
  }

  function last(s) {
    var top = byId("online-top"), el = byId("online-now");
    var mins = Math.max(0, Math.round((Date.now() - Date.parse(s.checked)) / 60000));
    if (!s.ok || typeof s.players !== "number" || isNaN(mins)) throw new Error("no count");
    var who = many(s.players, "player"), fresh = mins <= FRESH;
    if (el) el.textContent = (fresh ? "Online now: about " : "Last count: about ") + who + " on Auto, " + ago(mins) +
      ". Players behind strict routers are not counted.";
    if (top && fresh) {     /* the same count at the top, near the download */
      top.textContent = "About " + who + " online now in multiplayer (Auto), counted " + ago(mins) + ".";
      top.hidden = false;
    }
  }

  function two(h) { return (h < 10 ? "0" : "") + h; }
  function hours(data) {
    var box = byId("hours"), cols = [], i, all = 0, first = Infinity;
    for (i = 0; i < 24 / BLOCK; i++) cols.push({ from: two(i * BLOCK), to: two(i * BLOCK + BLOCK), sum: 0, n: 0, most: 0 });
    data.counts.forEach(function (c) {
      var when = new Date(c[0]), n = c[1];
      if (isNaN(when) || typeof n !== "number") return;
      var col = cols[Math.floor(when.getHours() / BLOCK)];     /* the reader's own time */
      col.sum += n; col.n++; col.most = Math.max(col.most, n);
      all++; first = Math.min(first, when.getTime());
    });
    var best = null, max = 0;
    cols.forEach(function (c) {
      c.mean = c.n >= LEAST ? c.sum / c.n : null;
      if (c.mean !== null && (!best || c.mean > best.mean)) best = c;
    });
    if (!best || !best.mean) return;
    max = Math.max(2, Math.ceil(best.mean / 2) * 2);

    var zone = "";
    try { zone = Intl.DateTimeFormat().resolvedOptions().timeZone || ""; } catch (e) { /* an old browser */ }
    byId("hours-sub").textContent = "Players online on average, in your time" + (zone ? " (" + zone.replace(/_/g, " ") + ")" : "");
    var plot = byId("hours-plot"), names = byId("hours-names"), body = byId("hours-rows");
    [0, max / 2, max].forEach(function (v) {
      var g = make("div", "grid");
      g.style.bottom = 100 * v / max + "%";
      g.appendChild(make("span", "", String(v)));
      plot.appendChild(g);
    });
    var row = make("div", "cols");
    cols.forEach(function (c) {
      var span = c.from + ":00 to " + c.to + ":00", mean = c.mean === null ? "too few counts" : c.mean.toFixed(1);
      var col = make("div", "col"), tip = make("div", "tip"), name = make("span", "", c.from), tr = make("tr");
      col.tabIndex = 0;
      col.setAttribute("role", "img");
      col.setAttribute("aria-label", span + ": " + mean + ", " + many(c.n, "count"));
      if (c.mean !== null) {
        var bar = make("div", "bar");
        bar.style.height = 100 * c.mean / max + "%";
        col.appendChild(bar);
        if (c === best) {
          var top = make("div", "top", mean);
          top.style.bottom = 100 * c.mean / max + "%";
          col.appendChild(top);
        }
      }
      tip.appendChild(make("strong", "", c.mean === null ? "Too few counts" : mean + " players"));
      tip.appendChild(make("span", "", span));
      tip.appendChild(make("br"));
      tip.appendChild(make("span", "", many(c.n, "count") + (c.n ? ", " + c.most + " at most" : "")));
      col.appendChild(tip);
      row.appendChild(col);
      name.appendChild(make("span", "to", "\u2013" + c.to));
      names.appendChild(name);
      tr.appendChild(make("td", "", c.from + ":00\u2013" + c.to + ":00"));
      [mean, c.n ? String(c.most) : "", String(c.n)].forEach(function (t) { tr.appendChild(make("td", "n", t)); });
      body.appendChild(tr);
    });
    plot.appendChild(row);
    byId("hours-note").textContent = "From " + many(all, "count") + " since " +
      new Date(first).toLocaleDateString("en", { day: "numeric", month: "long" }) +
      ", a few a day: a hint, not a timetable.";
    var from = cols.indexOf(best), to = from, len = cols.length;
    function near(c) { return c.mean !== null && c.mean >= NEAR * best.mean; }
    while (to - from < len - 1 && near(cols[(from + len - 1) % len])) from--;
    while (to - from < len - 1 && near(cols[(to + 1) % len])) to++;
    byId("hours-best").textContent = to - from >= len - 1 ? "So far no hour stands out." :
      "So far the most players are on between " + cols[(from + len) % len].from + ":00 and " + cols[to % len].to +
      ":00, your time.";
    box.hidden = false;
  }

  if (!window.fetch) return;
  read("status.json").then(last).catch(function () {
    var el = byId("online-now");
    if (el) el.textContent = "Online now: the count could not be read.";
  });
  if (byId("hours")) read("history.json").then(hours).catch(function () { /* no chart then */ });
})();
