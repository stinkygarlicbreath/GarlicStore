// Builds the app cards from store.json (the same list Garlic Store reads on the Miyoo).
function el(tag, cls, text) {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text != null) e.textContent = text;
  return e;
}
function size(b) {
  return b < 1048576 ? Math.ceil(b / 1024) + " KB" : (b / 1048576).toFixed(1) + " MB";
}
function card(app) {
  const c = el("article", "card");
  c.id = app.id;
  const icon = el("img", "icon"); icon.src = app.icon; icon.alt = "";
  c.append(icon);
  const head = el("div");
  head.append(el("h3", null, app.name));
  head.append(el("div", "meta", ["v" + app.version, app.category, size(app.size)].filter(Boolean).join("  ·  ")));
  head.append(el("p", "summary", app.summary));
  const chip = el("span", "dl-chip", ""); chip.hidden = true;
  head.append(chip);
  c.append(head);
  const body = el("div", "body");
  body.append(el("p", "desc", app.description));
  if (app.screenshots && app.screenshots.length) {
    const s = el("div", "shots");
    for (const src of app.screenshots) {
      const i = el("img"); i.src = src; i.alt = app.name + " screenshot"; i.loading = "lazy";
      i.onclick = () => show(src);
      s.append(i);
    }
    body.append(s);
  }
  if (app.changes) body.append(el("p", "changes", "New in " + app.version + ": " + app.changes));
  const act = el("div", "actions");
  const a = el("a", "btn", "Download " + app.name); a.href = app.download;
  act.append(a);
  act.append(el("span", "small", "Unzip into App/ on the SD card  ·  installs as App/" + app.folder));
  body.append(act);
  c.append(body);
  return c;
}
function show(src) {
  const v = document.getElementById("viewer");
  v.querySelector("img").src = src;
  v.hidden = false;
}
document.getElementById("viewer").onclick = () => { document.getElementById("viewer").hidden = true; };
fetch("store.json", { cache: "no-cache" })
  .then(r => r.json())
  .then(store => {
    const box = document.getElementById("apps");
    box.textContent = "";
    for (const app of store.apps) box.append(card(app));
    loadStats(store.apps);
  })
  .catch(() => { document.getElementById("apps").textContent = "Couldn't load the app list. Try reloading the page."; });

// Download panels: GitHub counts every download of a release file (website button and Garlic Store on the Miyoo alike).
// The numbers come live from GitHub's public API and are kept for 10 minutes. If they can't be loaded the panels stay hidden.
const REPO = "stinkygarlicbreath/GarlicStore";
function releaseCounts() {
  try {
    const hit = JSON.parse(sessionStorage.getItem("dl-counts") || "null");
    if (hit && Date.now() - hit.t < 600000) return Promise.resolve(hit.counts);
  } catch (e) {}
  return fetch("https://api.github.com/repos/" + REPO + "/releases?per_page=100")
    .then(r => { if (!r.ok) throw new Error("api"); return r.json(); })
    .then(list => {
      const counts = {};
      for (const rel of list) for (const a of rel.assets) {
        const m = /^(.+)-\d[^-]*\.zip$/.exec(a.name);
        if (m) counts[m[1]] = (counts[m[1]] || 0) + a.download_count;
      }
      try { sessionStorage.setItem("dl-counts", JSON.stringify({ t: Date.now(), counts })); } catch (e) {}
      return counts;
    });
}
function panel(label, n, big) {
  const p = el("div", big ? "stat big" : "stat");
  p.append(el("div", "num", n.toLocaleString()));
  p.append(el("div", "lbl", label));
  return p;
}
function loadStats(apps) {
  releaseCounts().then(counts => {
    if (!Object.keys(counts).length) return;
    const total = apps.reduce((t, a) => t + (counts[a.folder] || 0), 0);
    const box = document.getElementById("stats");
    box.append(panel(total === 1 ? "download" : "downloads", total, true));
    for (const a of apps) box.append(panel(a.name, counts[a.folder] || 0));
    document.getElementById("stats-section").hidden = false;
    for (const a of apps) {
      const chip = document.querySelector("#" + a.id + " .dl-chip");
      const n = counts[a.folder] || 0;
      chip.textContent = n.toLocaleString() + (n === 1 ? " download" : " downloads");
      chip.hidden = false;
    }
  }).catch(() => {});
}
