/* What the config page offers for zones and devices, and what it asks the bridge for: the whole script
 * of bridge/config/config.html, with a page that is only a tree of objects and a bridge that is a list
 * of answers. */
const fs = require("fs"), path = require("path"), assert = require("assert");
const page = fs.readFileSync(path.join(__dirname, "../../bridge/config/config.html"), "utf8");
const script = page.slice(page.indexOf("<script>") + 8, page.indexOf("</script>"));

class Node {
  constructor(tag) { this.tag = tag; this.kids = []; this.dataset = {}; this.on = {}; }
  append(...kids) { this.kids.push(...kids); }
  prepend(...kids) { this.kids.unshift(...kids); }
  replaceChildren(...kids) { this.kids = kids; }
  all() { return this.kids.flatMap(k => k instanceof Node ? [k, ...k.all()] : []); }
  querySelector(tag) { return this.all().find(n => n.tag === tag); }
  contains() { return false; }
  get lastChild() { return this.kids[this.kids.length - 1]; }
  get text() { return [this.textContent, ...this.kids.map(k => k instanceof Node ? k.text : k)].filter(Boolean).join(" "); }
  addEventListener(name, f) { this.on[name] = f; }
  scrollIntoView() {}
  focus() {}
  showModal() { this.open = true; setTimeout(() => this.close(answers.shift() ?? ""), 0); }
  close(value) { this.open = false; this.returnValue = value; asked.push(ids.title.textContent); this.on.close(); }
}
let answers = [], asked = [], sent = [], bridge = {}, home, ids;
/* bridge: what it says to a change, by its name, else ok. A function can change the home or fail. */
async function fetch(url, {body}) {
  let r;
  if (url === "/api/change") {
    sent.push(body.replace(/\n/g, "|"));
    r = bridge[body.split("\n")[0]] ?? {result: "ok"};
  } else r = bridge[url.slice(5)] ?? (url === "/api/home" ? home : url === "/api/schedules" ? {schedules: []} : {});
  if (typeof r === "function") r = r();
  return {ok: true, text: async () => JSON.stringify(r)};
}
function open(zones, devices, more) {
  ids = {};
  const nav = ["zones", "devices", "heating", "log", "bridge"].map(t => Object.assign(new Node("button"), {dataset: {tab: t}}));
  const document = {
    getElementById: id => ids[id] ??= new Node("div"), createElement: tag => new Node(tag),
    querySelectorAll: () => nav, querySelector: () => nav[0], activeElement: null
  };
  home = {ready: true, zones, devices: devices.map(d => ({needs: [], ...d})), hot_water: {name: "Hot water", device: null, control: null}, ...more};
  answers = []; asked = []; sent = []; bridge = {};
  const timer = (f, ms) => setTimeout(f, ms > 1000 ? 1e6 : 0).unref?.();
  const p = new Function("document", "sessionStorage", "location", "fetch", "setTimeout", "scrollTo", script + `
    return {draw: (h, t) => { home = h; tab = t; state = "unlocked"; key = "k"; draw(); }};`)(
    document, {getItem: () => null, setItem() {}, removeItem() {}}, {hostname: "a name"}, fetch, timer, () => 0);
  const list = () => document.getElementById("list");
  return {
    draw: tab => p.draw(home, tab), said: () => ids.said.textContent,
    card: words => list().kids.find(k => k.text.includes(words)),
    menu: (card, words) => card.all().find(n => n.tag === "select" && n.ariaLabel === words),
    async choose(card, words, value, ...says) {
      answers = says;
      const s = this.menu(card, words);
      assert(s.kids.some(o => String(o.value) === value), words + " offers " + value);
      s.value = value;
      s.onchange();
      await new Promise(r => setTimeout(r, 30));
    }
  };
}
const offers = s => s.kids.map(o => String(o.value));
const is = (a, b) => assert.deepStrictEqual(a, b);
const has = (card, words) => assert(card.text.includes(words), card.text);
const receiver = (id, more) => ({id, kind: "receiver", serial: "BP" + id, controls: true, interface: 1, water_max: 0, ...more});
const valve = (id, zone, more) => ({id, kind: "valve", serial: "VA" + id, zone, offset: 0, ...more});
const wall = (id, zone, more) => ({id, kind: "thermostat", serial: "RU" + id, zone, offset: 0, controls: false, ...more});
const zone = (id, controller, more) => ({id, name: "Room " + id, measuring: id + 10, controller, ...more});

const TESTS = {
  /* The bridge keeps 25 thermostats and receivers: one more can be in no zone. */
  async no_place() {
    const t = open([zone(1, 1)], [receiver(1), valve(11, 1), wall(20, undefined, {controls: undefined, needs: ["place"], wait: "no_zone"}), valve(21, undefined, {wait: "controllers"})]);
    t.draw("zones");
    const c = t.card("RU20");
    has(c, "supports 25 wall thermostats");
    is(c.querySelector("select"), undefined);
    has(t.card("VA21"), "more wall thermostats and receivers than the bridge supports");
    t.draw("devices");
    has(t.card("RU20"), "supports 25 wall thermostats");
    is(t.menu(t.card("RU20"), "Zone"), undefined);
    is(t.menu(t.card("VA11"), "Zone").disabled, false);
  },
  /* The need is also that of a thermostat with a place that controls the zone of one with none. */
  async no_place_in_a_zone() {
    const t = open([zone(1, 12), zone(2, 12)], [wall(11, 1, {controls: undefined, needs: ["place"]}), wall(12, 2, {controls: true, needs: ["place"]})]);
    t.draw("devices");
    is(["RU11", "RU12"].map(s => t.menu(t.card(s), "Zone").disabled), [true, false]);
  },
  /* What the text says can be done with the devices that hold it up. */
  async held_up() {
    const none = {unplaced: true}, ninth = wall(12, undefined, {...none, controls: undefined, needs: ["place"]});
    for (const [old, can] of [[ninth, false], [{id: 12, kind: "unknown", ...none}, false], [valve(12, undefined, none), true]]) {
      const t = open([zone(1, null)], [valve(11, 1), old, valve(20, undefined, {wait: "home"})]);
      t.draw("zones");
      is(t.card("VA20").text.includes("Select one to assign it"), can);
      t.draw("devices");
      is(!!t.menu(ids.list.kids.find(k => k.id === "d12"), "Zone"), can);
    }
  },
  /* Ten control the heating: one more is said to, and is in no menu. */
  async eleventh_controller() {
    const lacks = {needs: ["circuit"]};
    const t = open([zone(1, 1), zone(2, 12)], [receiver(1), receiver(3, lacks), valve(11, 1), wall(12, 2, {controls: true, ...lacks}), valve(13, 2, lacks)]);
    t.draw("zones");
    is(offers(t.menu(ids.list.kids.find(k => k.id === "z1"), "Controller")), ["none", "1 BP1"]);
    const own = t.menu(ids.list.kids.find(k => k.id === "z2"), "Controller");
    is([own.disabled, offers(own)], [true, ["12 RU12"]]);
    t.draw("devices");
    has(t.card("RU12"), "set its function to temperature measurement only");
    has(t.card("BP3"), "Remove one that is not needed");
    has(t.card("VA13"), "Select another one for the zone");
    is(offers(t.menu(t.card("RU12"), "Zone")).filter(o => o.startsWith("1 ")), []);
    t.draw("heating");
    has(t.card("RU12"), "more than 10 devices that control heating");
    bridge.device_controls = {result: "controllers_full"};
    await t.choose(t.card("RU12"), "Function", "yes");
    has({text: t.said()}, "already has 10 devices that control heating");
  },
  async all_zones_used() {
    const all = Array.from({length: 16}, (_, i) => zone(i + 1, null));
    const t = open(all, [...all.map(z => valve(z.id + 10, z.id)), valve(40, undefined, {wait: "no_zone"})]);
    t.draw("zones");
    has(t.card("VA40"), "All 16 zones are in use");
    assert(!t.card("VA40").text.includes("delete a zone"));
    is(offers(t.menu(t.card("VA40"), "Add to zone")).length, 17);
    is(t.menu(t.card("VA40"), "New zone with controller"), undefined);
    const o = open(all.map(z => ({...z, controller: 1})), [receiver(1), wall(41, undefined, {controls: true, needs: ["circuit"], wait: "no_zone"})]);
    o.draw("zones");
    has(o.card("RU41"), "To free a zone");
    assert(!o.card("RU41").text.includes("Add the device"));
    is(o.menu(o.card("RU41"), "Add to zone"), undefined);
  },
  async unknown_kind() {
    const t = open([zone(1, null)], [valve(11, 1), {id: 12, kind: "unknown", zone: 1}, {id: 13, kind: "unknown", unplaced: true}]);
    t.draw("devices");
    is(t.menu(t.card("VA11"), "Zone").disabled, false);
    const [inside, outside] = ["12", "13"].map(id => t.card("Device") && ids.list.kids.find(k => k.id === "d" + id));
    is(t.menu(inside, "Zone").disabled, true);
    is(t.menu(outside, "Zone"), undefined);
  },
  /* A thermostat with no zone of its own cannot be a zone's controller yet. */
  async controllers_to_choose() {
    const two = [receiver(1), receiver(2), wall(3, undefined, {controls: true, wait: "home"}), valve(11, 1), valve(20, undefined, {wait: "controllers"})];
    const t = open([zone(1, 1)], two);
    t.draw("zones");
    has(t.card("VA20"), "more than one Zone Controller");
    is(offers(t.menu(t.card("VA20"), "New zone with controller")), ["?", "none", "1 BP1", "2 BP2"]);
    is(offers(t.menu(t.card("RU3"), "New zone with controller")), ["?", "3 RU3"]);
  },
  async lost_controller() {
    for (const [wait, devices] of [["controller_full", []], ["controllers", [receiver(1)]],
      ["controllers", [receiver(1), wall(3, undefined, {controls: true, wait: "home"})]], ["home", []]]) {
      const t = open([zone(1, "lost")], [...devices, valve(11, 1), valve(20, undefined, {wait})]);
      t.draw("zones");
      if (wait !== "home") has(t.card("VA20"), "is not available");
      assert(!t.card("VA20").text.includes("Removed device"));
      /* "None" is said to the bridge: the lost one still counts there. */
      bridge.zone_new = {result: "ok", zone: 2};
      await t.choose(t.card("VA20"), "New zone with controller", "none", "yes");
      is(sent, ["zone_new|20 VA20|Zone 2", "zone_controller|2|none"]);
    }
  },
  async integrations() {
    const t = open([], [], {access: null}), KEY = "0123456789abcdef0123456789abcdef";
    const press = async (words, ...says) => {
      answers = says;
      t.card("Integrations").all().find(n => n.tag === "button" && n.textContent === words).onclick();
      await new Promise(r => setTimeout(r, 30));
    };
    const buttons = () => t.card("Integrations").all().filter(n => n.tag === "button").map(b => b.textContent);
    t.draw("bridge");
    is(buttons(), ["Create key"]);
    has(t.card("Integrations"), "change its settings and schedules");
    bridge.access_new = () => { home.access = {}; return {result: "ok", key: KEY}; };
    await press("Create key");
    has(t.card("Integrations"), KEY);
    is(buttons(), ["Done"]);
    await press("Done");
    assert(!t.card("Integrations").text.includes(KEY)); /* once */
    has(t.card("Integrations"), "Not since the bridge started");
    is(buttons(), ["Replace key", "Remove key"]);
    home.access = {used_s: 7300};
    t.draw("bridge");
    has(t.card("Integrations"), "2 hours ago");
    await press("Replace key", ""); /* said no */
    await press("Remove key", "");
    is(sent, ["access_new"]);
    await press("Replace key", "yes");
    has(t.card("Integrations"), KEY);
    await press("Done");
    bridge.access_new = {result: "not_kept"};
    await press("Replace key", "yes");
    assert(!t.card("Integrations").text.includes(KEY));
    bridge.access_remove = () => { home.access = null; return {result: "ok"}; };
    await press("Remove key", "yes");
    is(sent, ["access_new", "access_new", "access_new", "access_remove"]);
    is(buttons(), ["Create key"]);
  },
  async no_controller() {
    const t = open([zone(1, null)], [valve(11, 1), {id: 12, kind: "unknown", unplaced: true}, valve(20, undefined, {wait: "home"})]);
    t.draw("zones");
    bridge.zone_new = {result: "ok", zone: 2};
    await t.choose(t.card("VA20"), "New zone with controller", "none", "yes");
    is(sent, ["zone_new|20 VA20|Zone 2"]); /* it gets the first that comes */
  },
  async made_in_two() {
    const start = () => {
      const t = open([zone(1, 1)], [receiver(1), receiver(2), valve(11, 1), valve(20, undefined, {wait: "controllers"})]);
      t.draw("zones");
      bridge.zone_new = {result: "ok", zone: 2};
      return t;
    };
    const make = t => t.choose(t.card("VA20"), "New zone with controller", "2 BP2", "yes");
    const both = ["zone_new|20 VA20|Zone 2", "zone_controller|2|2 BP2"], half = "Zone 2 was created, but its controller may not be set. Check it on the zone's card.";
    let t = start();
    await make(t);
    is([sent, t.said()], [both, "Saved"]);
    /* The look at the home between the two fails, as does the one that is tried after it. */
    t = start();
    bridge.home = () => { throw Error("gone"); };
    await make(t);
    is([sent, t.said()], [both, "Saved"]);
    t = start();
    bridge.zone_controller = {result: "busy"};
    await make(t);
    is([sent, t.said()], [both, half]);
    t = start();
    bridge.zone_controller = () => { throw Error("gone"); };
    await make(t);
    is([sent, t.said()], [both, half]);
    /* It locks in between. */
    t = start();
    bridge.home = {state: "locked"};
    bridge.zone_controller = {state: "locked"};
    await make(t);
    is([sent, t.said()], [both, half]);
    /* The first is refused, or nobody answers the question. */
    t = start();
    bridge.zone_new = {result: "full"};
    await make(t);
    is(sent, both.slice(0, 1));
    assert(t.said().startsWith("Not saved."));
    t = start();
    await t.choose(t.card("VA20"), "New zone with controller", "2 BP2", "");
    is([sent, asked], [[], ["New zone name"]]);
  }
};
process.on("unhandledRejection", e => { console.error(e); process.exit(1); });
(async () => {
  for (const [name, test] of Object.entries(TESTS)) await test().catch(e => { console.error("test_page_zones, " + name + ":"); throw e; });
  console.log("test_page_zones: passed");
  process.exit(0);
})().catch(e => { console.error(e); process.exit(1); });
