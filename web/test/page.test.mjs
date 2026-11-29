// Tests for the banner logic of the device page (web/index.html).
// The logic block between the TP-LOGIC markers is extracted and run in a sandbox.
// Run: node --test web/test/page.test.mjs
import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";

const html = readFileSync(new URL("../index.html", import.meta.url), "utf8");
const m = html.match(/\/\*TP-LOGIC-START\*\/([\s\S]*?)\/\*TP-LOGIC-END\*\//);
assert.ok(m, "logic markers present");
const ctx = {};
vm.createContext(ctx);
vm.runInContext(m[1], ctx);
const { tpView, tpNum, tpDayLabel } = ctx;

const NOW = 1_800_000_000_000;
const fresh = { nowMs: NOW, lastOkMs: NOW - 1000, fetchError: false };
const good = () => ({
  device: "tank-pulse", state: "NO_CHANGE_SEEN", headline: "No change seen in the last 3 days", no_change_days: 3,
  live: { reading_usable: true, pressure_psi: 52.3, sample_age_s: 0.2, sensor_status: "reading" },
});

test("best state shown only with a current reading and at least one day", () => {
  const v = tpView(good(), fresh);
  assert.equal(v.state, "NO_CHANGE_SEEN");
  assert.equal(v.pressure, "52.3 psi");
  assert.match(v.note, /not an all-clear/);
});

test("fetch error, stale reply or no reply is UNKNOWN", () => {
  assert.equal(tpView(good(), { ...fresh, fetchError: true }).state, "UNKNOWN");
  assert.equal(tpView(good(), { nowMs: NOW, lastOkMs: NOW - 16000, fetchError: false }).state, "UNKNOWN");
  assert.equal(tpView(good(), { nowMs: NOW, lastOkMs: null, fetchError: false }).state, "UNKNOWN");
  assert.equal(tpView(null, fresh).state, "UNKNOWN");
  assert.equal(tpView(good(), undefined).state, "UNKNOWN");
});

test("unexpected payloads are UNKNOWN", () => {
  for (const bad of [{}, "x", 42, { ...good(), device: "other" }, { ...good(), state: "OK" }, { ...good(), state: "ok" },
                     { ...good(), state: undefined }]) {
    const v = tpView(bad, fresh);
    assert.equal(v.state, "UNKNOWN", JSON.stringify(bad));
    assert.equal(v.pressure, "-");
  }
});

test("best state with a non-current reading is downgraded to UNKNOWN", () => {
  const cases = [
    (s) => { s.live.reading_usable = false; },
    (s) => { s.live.pressure_psi = null; },
    (s) => { s.live.sample_age_s = 6; },
    (s) => { delete s.live.sample_age_s; },
    (s) => { delete s.live; },
    (s) => { s.live.pressure_psi = "52"; },
    (s) => { s.no_change_days = 0; },
    (s) => { delete s.no_change_days; },
  ];
  for (const f of cases) {
    const s = good();
    f(s);
    const v = tpView(s, fresh);
    assert.equal(v.state, "UNKNOWN", f.toString());
    assert.equal(v.pressure, "-");
  }
});

test("other states pass through but never claim an all-clear", () => {
  for (const st of ["CHECK", "LEARNING", "UNSUPPORTED", "UNKNOWN"]) {
    const s = { ...good(), state: st, headline: st + ": x" };
    const v = tpView(s, fresh);
    assert.equal(v.state, st);
    assert.doesNotMatch(v.headline + v.note, /\bOK\b|healthy/);
  }
  const l = tpView({ ...good(), state: "LEARNING" }, fresh);
  assert.match(l.note, /not an all-clear/);
});

test("pressure is hidden whenever the reading is not current, in any state", () => {
  const s = { ...good(), state: "CHECK", live: { reading_usable: false, pressure_psi: 40, sample_age_s: 0.1 } };
  assert.equal(tpView(s, fresh).pressure, "-");
});

test("number and day formatting never print NaN or null", () => {
  for (const v of [NaN, null, undefined, Infinity, "5"]) assert.equal(tpNum(v, 1), "-");
  assert.equal(tpNum(1.234, 2), "1.23");
  assert.equal(tpDayLabel({ start_utc: "2026-11-28T06:00:00Z", partial: false }), "2026-11-28");
  assert.equal(tpDayLabel({ start_utc: null, boot_id: 3, day_index: 0, partial: true }), "boot 3 day 1 (so far)");
});

test("the page has no external resources (works offline on the logger's access point)", () => {
  assert.doesNotMatch(html, /<script[^>]+src=/i);
  assert.doesNotMatch(html, /<link[^>]+href=/i);
  assert.doesNotMatch(html, /https?:\/\//i);
});

test("every POST from the page carries the X-Tank-Pulse header the logger requires", () => {
  const posts = html.match(/method:\s*"POST"[^}]*}/g) || [];
  assert.ok(posts.length >= 1, "page posts somewhere");
  for (const p of posts) assert.match(p, /"X-Tank-Pulse":\s*"1"/);
  assert.doesNotMatch(html, /<form[^>]+action=/i, "no plain form posts that would skip the header");
});


test("every POST route in the firmware refuses requests without the header", () => {
  const src = readFileSync(new URL("../../src/main.cpp", import.meta.url), "utf8");
  const routes = [...src.matchAll(/g_server\.on\("([^"]+)",\s*HTTP_POST,\s*\[\]\(\)\s*\{\s*([^\n]*)/g)];
  assert.ok(routes.length >= 5, "found the POST routes");
  for (const [, path, firstLine] of routes) assert.match(firstLine, /if \(!from_own_page\(\)\) return;/, path);
  assert.match(src, /collectHeaders\(/);
});
