/* What the config page offers for zones and devices, and what it asks the bridge for: the whole script
 * of the config page as it is built (bridge/config/config_html.sh), with a page that is only a tree of objects and a bridge that is a list
 * of answers. */
const fs = require("fs"), path = require("path"), assert = require("assert");
const config = path.join(__dirname, "../../bridge/config");
const page = require("child_process").execFileSync("sh", [path.join(config, "config_html.sh")], {encoding: "utf8"});
const DEFAULTS = JSON.parse(fs.readFileSync(path.join(config, "defaults.json"), "utf8"));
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
  showModal() { this.open = true; setTimeout(() => { const a = answers.shift() ?? ""; this.close(typeof a === "function" ? a() : a); }, 0); }
  close(value) { this.open = false; this.returnValue = value; asked.push(ids.title.textContent); this.on.close(); }
}
let answers = [], asked = [], sent = [], bridge = {}, home, ids;
/* What defaults.json has must be a week that the bridge takes. */
for (const [part, min, max] of [["zones", 500, 2500], ["hot_water", 3000, 6500]]) {
  const {week, ends} = DEFAULTS[part];
  assert(["next", "indefinite"].includes(ends) || ends >= 60 && ends <= 86400 && ends % 60 === 0, part);
  assert.deepStrictEqual(week.flatMap(p => p.days).sort(), ["fri", "mon", "sat", "sun", "thu", "tue", "wed"], part);
  for (const {blocks} of week) {
    assert(blocks[0].from === "00:00" && blocks.length <= 12, part);
    blocks.forEach((b, i) => assert(/^([01]\d|2[0-3]):[0-5]\d$/.test(b.from) && (!i || b.from > blocks[i - 1].from)
      && (b.on ? b.target >= min && b.target <= max : b.on === false), part + " " + b.from));
  }
}
/* bridge: what it says to a request, "POST zones", else that it was done. A function can change the home or fail.
 * What is sent is kept with its body, 'POST zones {"name":"Zone 2"}'. */
async function fetch(url, {method, body}) {
  const what = url.slice(url.startsWith("/api/v1/") ? 8 : 5), {zones, devices, hot_water, apps, ...rest} = home;
  if (method !== "GET") sent.push([method, what, body].filter(x => x !== undefined).join(" "));
  let r = bridge[method + " " + what];
  if (typeof r === "function") r = r();
  r ??= method !== "GET" ? "" : {bridge: rest, zones: {zones}, devices: {devices}, hot_water, apps: apps || {error: "not_found"}}[what] ?? {};
  return {ok: !r.error && !r.state, status: r.state ? 403 : 409, headers: {get: () => 0}, text: async () => r && JSON.stringify(r)};
}
function open(zones, devices, more) {
  ids = {};
  const nav = ["zones", "devices", "heating", "log", "bridge"].map(t => Object.assign(new Node("button"), {dataset: {tab: t}}));
  const document = {
    getElementById: id => ids[id] ??= new Node("div"), createElement: tag => new Node(tag),
    querySelectorAll: () => nav, querySelector: () => nav[0], activeElement: null
  };
  home = {ready: true, key: null, zones, devices: devices.map(d => ({needs: [], reach: "heard", ...d})), hot_water: {name: "Hot water", device: null, control: null}, ...more};
  answers = []; asked = []; sent = []; bridge = {};
  const timer = (f, ms) => setTimeout(f, ms > 1000 ? 1e6 : 0).unref?.();
  const p = new Function("document", "sessionStorage", "location", "fetch", "setTimeout", "scrollTo", script + `
    return {pass, expire: () => { statusAt = 0; }, draw: (h, t) => { home = h; tab = t; state = "unlocked"; key = "k"; draw(); }};`)(
    document, {getItem: () => null, setItem() {}, removeItem() {}}, {hostname: "a name", reload: () => reloads++}, fetch, timer, () => 0);
  const list = () => document.getElementById("list");
  let reloads = 0;
  return {
    draw: tab => p.draw(home, tab), pass: p.pass, expire: p.expire, reloads: () => reloads, text: () => list().text, said: () => ids.said.textContent,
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
const receiver = (n, more) => ({id: "BP" + n, kind: "receiver", controls: true, interface: 1, water_max: 0, ...more});
const valve = (n, zone, more) => ({id: "VA" + n, kind: "valve", zone, offset: 0, ...more});
const wall = (n, zone, more) => ({id: "RU" + n, kind: "thermostat", zone, offset: 0, controls: false, ...more});
const unknown = (n, more) => ({id: "slot" + n, kind: "unknown", ...more});
const zone = (id, controller, more) => ({id, name: "Room " + id, measuring: "VA" + (id + 10), controller, schedule: false, on: true, target: 2000, follows: false, reach: "heard", ...more});
const card = id => ids.list.kids.find(k => k.id === id);

const MAKES = 'POST zones {"name":"Zone 2","device":"VA20"}';

const TESTS = {
  /* The bridge keeps 25 thermostats and receivers: one more can be in no zone. */
  async no_place() {
    const t = open([zone(1, "BP1")], [receiver(1), valve(11, 1), wall(20, undefined, {controls: undefined, needs: ["place"], wait: "no_zone"}), valve(21, undefined, {wait: "controllers"})]);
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
    const t = open([zone(1, "RU12"), zone(2, "RU12")], [wall(11, 1, {controls: undefined, needs: ["place"]}), wall(12, 2, {controls: true, needs: ["place"]})]);
    t.draw("devices");
    is(["RU11", "RU12"].map(s => t.menu(t.card(s), "Zone").disabled), [true, false]);
  },
  /* What the text says can be done with the devices that hold it up. */
  async held_up() {
    const none = {unplaced: true}, ninth = wall(12, undefined, {...none, controls: undefined, needs: ["place"]});
    for (const [old, can] of [[ninth, false], [unknown(12, none), false], [valve(12, undefined, none), true]]) {
      const t = open([zone(1, null)], [valve(11, 1), old, valve(20, undefined, {wait: "home"})]);
      t.draw("zones");
      is(t.card("VA20").text.includes("Select one to assign it"), can);
      t.draw("devices");
      is(!!t.menu(card("d" + old.id), "Zone"), can);
    }
  },
  /* Ten control the heating: one more is said to, and is in no menu. */
  async eleventh_controller() {
    const lacks = {needs: ["circuit"]};
    const t = open([zone(1, "BP1"), zone(2, "RU12")], [receiver(1), receiver(3, lacks), valve(11, 1), wall(12, 2, {controls: true, ...lacks}), valve(13, 2, lacks)]);
    t.draw("zones");
    is(offers(t.menu(card("z1"), "Controller")), ["none", "BP1"]);
    const own = t.menu(card("z2"), "Controller");
    is([own.disabled, offers(own)], [true, ["RU12"]]);
    t.draw("devices");
    has(t.card("RU12"), "set its function to temperature measurement only");
    has(t.card("BP3"), "Remove one that is not needed");
    has(t.card("VA13"), "Select another one for the zone");
    is(offers(t.menu(t.card("RU12"), "Zone")).filter(o => o.startsWith("1 ")), []);
    t.draw("heating");
    has(t.card("RU12"), "more than 10 devices that control heating");
    bridge["PATCH devices/RU12"] = {error: "controllers_full"};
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
    const o = open(all.map(z => ({...z, controller: "BP1"})), [receiver(1), wall(41, undefined, {controls: true, needs: ["circuit"], wait: "no_zone"})]);
    o.draw("zones");
    has(o.card("RU41"), "To free a zone");
    assert(!o.card("RU41").text.includes("Add the device"));
    is(o.menu(o.card("RU41"), "Add to zone"), undefined);
  },
  async unknown_kind() {
    const t = open([zone(1, null)], [valve(11, 1), unknown(12, {zone: 1}), unknown(13, {unplaced: true})]);
    t.draw("devices");
    is(t.menu(t.card("VA11"), "Zone").disabled, false);
    const [inside, outside] = ["dslot12", "dslot13"].map(card);
    is(t.menu(inside, "Zone").disabled, true);
    is(t.menu(outside, "Zone"), undefined);
  },
  /* A thermostat with no zone of its own cannot be a zone's controller yet. */
  async controllers_to_choose() {
    const two = [receiver(1), receiver(2), wall(3, undefined, {controls: true, wait: "home"}), valve(11, 1), valve(20, undefined, {wait: "controllers"})];
    const t = open([zone(1, "BP1")], two);
    t.draw("zones");
    has(t.card("VA20"), "more than one Zone Controller");
    is(offers(t.menu(t.card("VA20"), "New zone with controller")), ["?", "none", "BP1", "BP2"]);
    is(offers(t.menu(t.card("RU3"), "New zone with controller")), ["?", "RU3"]);
  },
  async lost_controller() {
    for (const [wait, devices] of [["controller_full", []], ["controllers", [receiver(1)]],
      ["controllers", [receiver(1), wall(3, undefined, {controls: true, wait: "home"})]], ["home", []]]) {
      const t = open([zone(1, undefined, {controller_lost: true})], [...devices, valve(11, 1), valve(20, undefined, {wait})]);
      t.draw("zones");
      if (wait !== "home") has(t.card("VA20"), "is not available");
      assert(!t.card("VA20").text.includes("Removed device"));
      /* "None" is said to the bridge: the lost one still counts there. */
      bridge["POST zones"] = {id: 2};
      await t.choose(t.card("VA20"), "New zone with controller", "none", "yes");
      is(sent, [MAKES, 'PATCH zones/2 {"controller":null}']);
    }
  },
  async integrations() {
    const t = open([], [], {}), KEY = "0123456789abcdef0123456789abcdef";
    const press = async (words, ...says) => {
      answers = says;
      t.card("Integrations").all().find(n => n.tag === "button" && n.textContent === words).onclick();
      await new Promise(r => setTimeout(r, 30));
    };
    const buttons = () => t.card("Integrations").all().filter(n => n.tag === "button").map(b => b.textContent);
    t.draw("bridge");
    is(buttons(), ["Create key"]);
    has(t.card("Integrations"), "change its settings and schedules");
    bridge["POST key"] = () => { home.key = {}; return {key: KEY}; };
    await press("Create key");
    has(t.card("Integrations"), KEY);
    is(buttons(), ["Done"]);
    await press("Done");
    assert(!t.card("Integrations").text.includes(KEY)); /* once */
    has(t.card("Integrations"), "Not since the bridge started");
    is(buttons(), ["Replace key", "Remove key"]);
    home.key = {used_s: 7300};
    t.draw("bridge");
    has(t.card("Integrations"), "2 hours ago");
    await press("Replace key", ""); /* said no */
    await press("Remove key", "");
    is(sent, ["POST key"]);
    await press("Replace key", "yes");
    has(t.card("Integrations"), KEY);
    await press("Done");
    bridge["POST key"] = {error: "not_kept"};
    await press("Replace key", "yes");
    assert(!t.card("Integrations").text.includes(KEY));
    bridge["DELETE key"] = () => { home.key = null; };
    await press("Remove key", "yes");
    is(sent, ["POST key", "POST key", "POST key", "DELETE key"]);
    is(buttons(), ["Create key"]);
  },
  async no_controller() {
    const t = open([zone(1, null)], [valve(11, 1), unknown(12, {unplaced: true}), valve(20, undefined, {wait: "home"})]);
    t.draw("zones");
    bridge["POST zones"] = {id: 2};
    await t.choose(t.card("VA20"), "New zone with controller", "none", "yes");
    is(sent, [MAKES]); /* it gets the first that comes */
  },
  async made_in_two() {
    const start = () => {
      const t = open([zone(1, "BP1")], [receiver(1), receiver(2), valve(11, 1), valve(20, undefined, {wait: "controllers"})]);
      t.draw("zones");
      bridge["POST zones"] = {id: 2};
      return t;
    };
    const make = t => t.choose(t.card("VA20"), "New zone with controller", "BP2", "yes");
    const both = [MAKES, 'PATCH zones/2 {"controller":"BP2"}'], half = "Zone 2 was created, but its controller may not be set. Check it on the zone's card.";
    let t = start();
    await make(t);
    is([sent, t.said()], [both, "Saved"]);
    /* The look at the home between the two fails, as does the one that is tried after it. */
    t = start();
    bridge["GET bridge"] = () => { throw Error("gone"); };
    await make(t);
    is([sent, t.said()], [both, "Saved"]);
    t = start();
    bridge["PATCH zones/2"] = {error: "busy"};
    await make(t);
    is([sent, t.said()], [both, half]);
    t = start();
    bridge["PATCH zones/2"] = () => { throw Error("gone"); };
    await make(t);
    is([sent, t.said()], [both, half]);
    /* It locks in between. */
    t = start();
    bridge["GET bridge"] = {state: "locked"};
    bridge["PATCH zones/2"] = {state: "locked"};
    await make(t);
    is([sent, t.said()], [both, half]);
    /* The first is refused, or nobody answers the question. */
    t = start();
    bridge["POST zones"] = {error: "full"};
    await make(t);
    is(sent, both.slice(0, 1));
    assert(t.said().startsWith("Not saved."));
    t = start();
    await t.choose(t.card("VA20"), "New zone with controller", "BP2", "");
    is([sent, asked], [[], ["New zone name"]]);
  },
  /* Each setting as the bridge takes it. */
  async settings() {
    const press = async (card, words, ...says) => {
      answers = says;
      card.all().find(n => n.tag === "button" && n.textContent === words).onclick();
      await new Promise(r => setTimeout(r, 40));
    };
    const two = [receiver(1, {zones_to_take: [2]}), wall(12, 2, {controls: true, interface: 71, water_max: 55}), valve(11, 1), valve(13, 1)];
    const t = open([zone(1, "BP1", {new: true}), zone(2, null)], two, {hot_water: {name: "Tank", device: "RU12", control: null, min: 3000, max: 6000, tank: true, reach: "heard", schedule: false, on: false},
      time_zone: "GMT0", day: 0, time: "12:00", apps: {name: "Matter", list: [{id: 7, name: "One"}]}});
    t.draw("zones");
    await press(t.card("Use Wireless"), "Yes");
    await press(t.card("Use Wireless"), "No");
    await press(card("z1"), "Done");
    await t.choose(card("z1"), "Controller", "none");
    await t.choose(card("z1"), "Measured by", "VA13");
    await press(card("z1"), "Rename", "yes");
    is(sent, ['PATCH devices/BP1 {"take_zones":true}', 'PATCH devices/BP1 {"take_zones":false}', 'PATCH zones/1 {"new":false}', 'PATCH zones/1 {"controller":null}',
      'PATCH zones/1 {"measuring":"VA13"}', 'PATCH zones/1 {"name":"Room 1"}']);
    sent.length = 0;
    t.draw("devices");
    await t.choose(t.card("VA11"), "Zone", "2");
    const offset = t.card("VA11").all().find(n => n.tag === "input");
    offset.valueAsNumber = -0.7;
    offset.reportValidity = () => true;
    await press(t.card("VA11"), "Save");
    await press(t.card("VA11"), "Remove", "yes");
    is(sent, ['PATCH devices/VA11 {"zone":2}', 'PATCH devices/VA11 {"offset":-70}', "DELETE devices/VA11"]);
    sent.length = 0;
    t.draw("heating");
    await t.choose(t.card("RU12"), "Function", "no");
    await press(t.card("RU12"), "No limit");
    await press(t.card("BP1"), "Change", "200", "yes").catch(() => 0);
    await press(t.card("BP1"), "Change", "71", "yes");
    await t.choose(card("water"), "Hot water controller", "BP1");
    await t.choose(card("water"), "Hot water controller", "none", "yes");
    await t.choose(card("water"), "Controlled from", "none");
    await press(card("water"), "Rename", "yes");
    is(sent, ['PATCH devices/RU12 {"controls":false}', 'PATCH devices/RU12 {"water_max":0}', 'PATCH devices/BP1 {"interface":200}', 'PATCH devices/BP1 {"interface":71}',
      'PATCH hot_water {"device":"BP1"}', 'PATCH hot_water {"device":null}', 'PATCH hot_water {"control":null}', 'PATCH hot_water {"name":"Tank"}']);
    sent.length = 0;
    t.draw("bridge");
    await press(t.card("Matter apps"), "Remove", "yes");
    await press(t.card("Matter apps"), "Add an app");
    home.apps.open_s = 100;
    t.draw("bridge");
    await press(t.card("Matter apps"), "Stop");
    is(sent, ["DELETE apps/7", "POST apps/window", "DELETE apps/window"]);
  },
  async weeks() {
    const wait = () => new Promise(r => setTimeout(r, 60));
    const press = async (words, ...says) => {
      answers = says;
      ids.list.all().find(n => n.tag === "button" && n.textContent === words).onclick();
      await wait();
    };
    const EVERY = ["mon", "tue", "wed", "thu", "fri", "sat", "sun"], base = {time_zone: "GMT0", day: 2, time: "12:00"};
    const at = (from, target) => target === undefined ? {from, on: false} : {from, on: true, target};
    /* What is read back is what was sent, with a target on a block that is off. */
    const takes = path => {
      bridge["PUT " + path] = () => {
        const now = JSON.parse(sent[sent.length - 1].split(" ").slice(2).join(" "));
        bridge["GET " + path] = {ends: "next", ...now, week: now.week.map(p => ({...p, blocks: p.blocks.map(b => b.on ? b : {...b, target: 500})}))};
      };
    };
    let t = open([zone(1, "BP1"), zone(2, "BP1", {schedule: true, on: false, target: 500, follows: false, scheduled: {on: true, target: 2050}, ends: "next"}),
      zone(3, null, {schedule: undefined}), zone(4, null, {on: undefined}), zone(5, null, {schedule: true, follows: true, scheduled: {on: true, target: 1900}})], [receiver(1), valve(11, 1), valve(12, 2)], base);
    t.draw("zones");
    has(card("z1"), "No schedule. Set to 20 °C.");
    has(card("z2"), "Manual: off until the next scheduled change. Scheduled: 20.5 °C.");
    has(card("z3"), "Loading...");
    has(card("z4"), "Waiting for data from its devices.");
    has(card("z5"), "On schedule: 19 °C.");
    await press("Resume schedule");
    is(sent, ["DELETE zones/2/manual"]);
    bridge["DELETE zones/2/manual"] = {error: "busy"};
    await press("Resume schedule");
    has({text: t.said()}, "The command could not be sent");
    bridge["DELETE zones/2/manual"] = {error: "not_here"};
    await press("Resume schedule");
    has({text: t.said()}, "does not send commands");
    /* A new one. */
    sent.length = 0;
    takes("zones/1/schedule");
    /* It opens with what defaults.json has, and nothing is sent before Save. */
    await press("Add a schedule");
    is(ids.list.all().filter(n => n.tag === "select" && /set to/.test(n.ariaLabel || "")).map(n => +n.value), DEFAULTS.zones.week[0].blocks.map(b => b.target / 100));
    await press("Cancel");
    is(sent, []);
    has(card("z1"), "No schedule.");
    await press("Add a schedule");
    await t.choose(ids.list, "Manual changes last", "indefinite");
    await press("Save");
    is(sent, ["PUT zones/1/schedule " + JSON.stringify({week: DEFAULTS.zones.week, ends: "indefinite"})]);
    is(t.said(), "Saved");
    /* One that is there, with its days grouped as the page has no choice for, and copied to another zone. */
    sent.length = 0;
    t.draw("zones");
    bridge["GET zones/2/schedule"] = {ends: "indefinite", week: [{days: ["mon", "sun"], blocks: [{...at("00:00"), target: 500}, at("07:00", 2150)]}, {days: EVERY.slice(1, 6), blocks: [at("00:00", 1500)]}]};
    takes("zones/2/schedule");
    takes("zones/1/schedule");
    await press("Edit schedule");
    is(ids.list.all().filter(n => n.tag === "h2").length, 8);
    await press("Copy to other zones");
    const other = ids.list.all().find(n => n.tag === "input" && n.type === "checkbox");
    other.onchange({target: {checked: true}});
    await press("Save");
    const each = EVERY.map(d => ({days: [d], blocks: d === "mon" || d === "sun" ? [at("00:00"), at("07:00", 2150)] : [at("00:00", 1500)]}));
    is(sent, ["PUT zones/2/schedule " + JSON.stringify({week: each, ends: "indefinite"}), "PUT zones/1/schedule " + JSON.stringify({week: each})]);
    is(t.said(), "Saved");
    /* The bridge has another one afterwards, or refuses it: it stays open. */
    for (const [answer, words] of [[{error: "no_time_zone"}, "Set the time zone first."], [undefined, "Try again."], [{state: "locked"}, "Configuration was locked."]]) {
      t.draw("zones");
      bridge["GET zones/2/schedule"] = {ends: "next", week: [{days: EVERY, blocks: [at("00:00", 1500)]}]};
      bridge["PUT zones/2/schedule"] = answer;
      await press("Edit schedule");
      bridge["GET zones/2/schedule"] = {ends: "next", week: [{days: EVERY, blocks: [at("00:00", 1600)]}]};
      await press("Save");
      has({text: t.said()}, words);
      if (!answer?.state) await press("Cancel");
    }
    /* Hot water that a relay switches has no temperature. */
    t = open([], [receiver(1)], {...base, hot_water: {name: "Tank", device: "BP1", control: null, reach: "heard", schedule: true, on: true, follows: true, scheduled: {on: true}}});
    t.draw("zones");
    has(card("z0"), "On schedule: on.");
    bridge["GET hot_water/schedule"] = {ends: "next", week: [{days: EVERY, blocks: [at("00:00"), {from: "06:00", on: true}]}]};
    await press("Edit schedule");
    bridge["PUT hot_water/schedule"] = "";
    await press("Save");
    is([sent, t.said()], [["PUT hot_water/schedule " + JSON.stringify({week: [{days: EVERY, blocks: [at("00:00"), at("06:00", 5500)]}], ends: "next"})], "Saved"]);
    t.draw("zones");
    sent.length = 0;
    await press("Edit schedule");
    await press("Delete schedule", "yes");
    is(sent, ["DELETE hot_water/schedule"]);
    /* A new one opens with what defaults.json has too. */
    home.hot_water = {name: "Tank", device: "BP1", control: null, reach: "heard", schedule: false, on: true};
    t.draw("zones");
    await press("Add a schedule");
    is(ids.list.all().filter(n => /, (time|set to)$/.test(n.ariaLabel || "")).map(n => n.value),
      DEFAULTS.hot_water.week[0].blocks.flatMap((b, i) => [...(i ? [b.from] : []), b.on ? "on" : "off"]));
    sent.length = 0;
    takes("hot_water/schedule");
    await press("Save");
    is(sent, ["PUT hot_water/schedule " + JSON.stringify({week: DEFAULTS.hot_water.week, ends: DEFAULTS.hot_water.ends})]);
    t.draw("zones");
    home.hot_water.schedule = true;
    /* A week that never turns it on says what that means for a tank, until a time does. */
    const NEVER = "never turns the hot water on";
    const note = () => ids.list.all().find(n => (n.textContent || "").includes(NEVER));
    t.draw("zones");
    bridge["GET hot_water/schedule"] = {ends: "next", week: [{days: EVERY, blocks: [at("00:00")]}]};
    await press("Edit schedule");
    is(note().hidden, false);
    has(note(), "legionella");
    const menu = ids.list.all().find(n => n.tag === "select" && /set to/.test(n.ariaLabel || ""));
    menu.value = "on";
    menu.onchange();
    is(note().hidden, true);
    await press("Cancel");
  },
  /* Hot water that stays off is a risk for a tank, and off for a while is not. */
  async water_off() {
    const t = open([zone(1, "BP1", {schedule: false, on: false})], [receiver(1)]);
    const says = more => {
      home.hot_water = {name: "Tank", device: "BP1", control: null, reach: "heard", on: false, ...more};
      t.draw("zones");
      return t.card("Tank").text.includes("legionella");
    };
    is(says({schedule: false}), true);
    is(says({schedule: false, ends: "indefinite"}), true);
    is(says({schedule: true, follows: false, ends: "indefinite", scheduled: {on: true}}), true);
    is(says({schedule: false, on: true}), false);
    is(says({schedule: false, ends: 1800, left_s: 60}), false);
    is(says({schedule: true, follows: true, scheduled: {on: false}}), false);
    is(says({schedule: true, follows: false, ends: "next", scheduled: {on: true}}), false);
    is(says({}), false); /* not known yet */
    is(says({schedule: false, on: undefined}), false);
    assert(!t.card("Room 1").text.includes("legionella"));
  },
  /* A change by hand, with an end of its own only where that is not the zone's default. */
  async manual() {
    const t = open([zone(1, "BP1"), zone(2, "BP1", {schedule: true, follows: true, scheduled: {on: true, target: 2050}}), zone(3, null, {on: undefined}),
      zone(4, null, {on: false, target: 500}), zone(5, null, {schedule: true, ends: 3600, left_s: 1200, scheduled: {on: false}, command: "sending"}),
      zone(6, null, {ends: 900, left_s: 0, command: "given_up"})], [receiver(1)], {time_zone: "GMT0", day: 2, time: "23:50"});
    t.draw("zones");
    const press = async (card, words, ...says) => {
      answers = says;
      card.all().find(n => n.tag === "button" && n.textContent === words).onclick();
      await new Promise(r => setTimeout(r, 60));
      const now = sent;
      sent = [];
      return now;
    };
    const set = (values, answer = "yes") => () => {
      const menus = ids.more.all().filter(n => n.tag === "select");
      for (const [words, value] of Object.entries(values)) {
        const s = menus.find(n => n.ariaLabel === words);
        assert(s && offers(s).includes(String(value)), words + " offers " + value + ": " + menus.map(n => n.ariaLabel + " " + offers(n)));
        s.value = String(value);
        s.onchange();
      }
      return answer;
    };
    const z = n => t.card("Room " + n);
    is(await press(z(1), "Set temperature", set({Temperature: 21.5})), ['PUT zones/1/manual {"on":true,"target":2150}']);
    is(await press(z(1), "Set temperature", set({Temperature: "off", Duration: 5400})), ['PUT zones/1/manual {"on":false,"ends":5400}']);
    is(await press(z(1), "Set temperature", set({Temperature: 18}, "")), []);
    is(await press(z(1), "Set temperature", () => { is(offers(ids.more.all().filter(n => n.tag === "select")[1]).includes("next"), false); return ""; }), []);
    /* With a schedule its default counts, and one that is not in the list is offered. */
    bridge["GET zones/2/schedule"] = {ends: 1200, week: []};
    is(await press(z(2), "Set temperature", set({Temperature: 19})), ['PUT zones/2/manual {"on":true,"target":1900}']);
    is(await press(z(2), "Set temperature", set({Duration: 1200})), ['PUT zones/2/manual {"on":true,"target":2000}']);
    is(await press(z(2), "Set temperature", set({Duration: "next"})), ['PUT zones/2/manual {"on":true,"target":2000,"ends":"next"}']);
    is(await press(z(2), "Set temperature", set({Duration: "indefinite"})), ['PUT zones/2/manual {"on":true,"target":2000,"ends":"indefinite"}']);
    bridge["GET zones/2/schedule"] = {error: "busy"};
    is(await press(z(2), "Set temperature", "yes"), []);
    delete bridge["GET zones/2/schedule"];
    assert(!z(3).text.includes("Set temperature"));
    is(await press(z(4), "Set temperature", "yes"), ['PUT zones/4/manual {"on":false}']);
    assert(/Manual: 20 °C until [0-9:]+[^.]*\. Scheduled: off\./.test(z(5).text), z(5).text); /* by this browser's clock */
    has(z(5), "Sending.");
    is(await press(z(5), "Resume schedule"), ["DELETE zones/5/manual"]);
    has(z(6), "ending now");
    has(z(6), "The device did not confirm the latest change.");
    assert(!z(6).text.includes("End now"));
    /* A build that sends nothing says so. */
    bridge["PUT zones/1/manual"] = {error: "not_here"};
    await press(z(1), "Set temperature", "yes");
    has({text: t.said()}, "does not send commands");
    /* Hot water of a relay, and over OpenTherm. */
    for (const relay of [true, false]) {
      home.hot_water = {name: "Tank", device: "BP1", control: null, reach: "heard", schedule: false, on: true, ends: 1800, left_s: 60, ...(relay ? {} : {target: 5000, min: 3000, max: 6000})};
      if (!relay) home.devices[0].interface = 71;
      t.draw("zones");
      has(t.card("Tank"), relay ? "Manual: on until" : "Manual: 50 °C until");
      is(await press(t.card("Tank"), "End now"), ["DELETE hot_water/manual"]);
      is(await press(t.card("Tank"), relay ? "Turn on or off" : "Set temperature", set(relay ? {"Hot water": "on", Duration: 3600} : {Temperature: 55, Duration: 3600})),
        [relay ? 'PUT hot_water/manual {"on":true,"ends":3600}' : 'PUT hot_water/manual {"on":true,"target":5500,"ends":3600}']);
    }
  },
  /* An update goes in blocks, each sent again if its answer was lost, and the page loads again after the restart. */
  async update() {
    const t = open([], []), file = (head, n) => { const b = Buffer.alloc(n, 7); b.write(head); return Object.assign(new Blob([b]), {name: "tado-bridge.update"}); };
    const pick = async (f, ...says) => {
      answers = says; asked = []; sent = [];
      t.draw("bridge");
      const input = ids.list.all().find(n => n.type === "file");
      input.files = [f];
      input.onchange();
      await new Promise(r => setTimeout(r, 200));
      return sent.map(s => s.replace(" [object Blob]", ""));
    };
    bridge["GET status"] = {firmware: "x", up_s: 5000};
    t.draw("bridge");
    await t.pass();
    assert(!t.text().includes("Firmware update")); /* a board that takes none */
    bridge["GET status"].updates = true;
    t.expire();
    await t.pass();
    has({text: t.text()}, "Firmware update");
    bridge["GET status"].trial = true;
    t.expire();
    await t.pass();
    has({text: t.text()}, "Do not restart the bridge");
    assert(ids.list.all().find(n => n.textContent === "Select file").disabled);
    delete bridge["GET status"].trial;
    t.expire();
    await t.pass();
    is(await pick(file("\x7fELF", 5000), "yes"), []);
    has({text: t.said()}, "not an update file");
    is(await pick(file("TFW1", 1024), "yes"), []); /* with no image in it */
    is(await pick(file("TFW1", 3000), ""), []);
    is(await pick(file("TFW1", 3000), "yes"), ["POST update/0/2", "POST update/1/2", "POST update/2/2"]);
    has({text: ids.how.textContent}, "will restart");
    is([t.reloads(), ids.ask.hidden], [0, true]);
    t.expire();
    await t.pass();
    is(t.reloads(), 0); /* the old one still answers */
    bridge["GET status"] = {firmware: "y", up_s: 4, updates: true};
    t.expire();
    await t.pass();
    is(t.reloads(), 1);
    let lost = 2;
    bridge["POST update/1/2"] = () => { if (lost-- > 0) throw Error("lost"); return ""; };
    is(await pick(file("TFW1", 3000), "yes"), ["POST update/0/2", "POST update/1/2", "POST update/1/2", "POST update/1/2", "POST update/2/2"]);
    bridge["POST update/1/2"] = {error: "this image is the one running"};
    is(await pick(file("TFW1", 3000), "yes"), ["POST update/0/2", "POST update/1/2"]);
    has({text: t.said()}, "Not updated: this image is the one running.");
    bridge["POST update/1/2"] = {state: "locked"};
    is(await pick(file("TFW1", 3000), "yes"), ["POST update/0/2", "POST update/1/2"]);
    has({text: ids.how.textContent}, "locked");
    bridge["POST update/1/2"] = () => { throw Error("gone"); };
    is((await pick(file("TFW1", 3000), "yes")).length, 6);
    has({text: t.said()}, "stopped responding");
    /* The last block's answer is lost and the bridge restarts: that is no failure. */
    delete bridge["POST update/1/2"];
    let again = false;
    bridge["POST update/2/2"] = () => { if (again) return {state: "locked"}; again = true; throw Error("lost"); };
    bridge["GET status"] = {firmware: "y", up_s: 500, updates: true};
    t.expire();
    await t.pass();
    const before = t.reloads();
    await pick(file("TFW1", 3000), "yes");
    has({text: ids.how.textContent}, "will restart");
    bridge["GET status"] = {firmware: "z", up_s: 3, updates: true};
    t.expire();
    await t.pass();
    is(t.reloads(), before + 1);
  },
  /* While it listens to another bridge there is no home to ask for. */
  async listening() {
    const t = open([], [], {listening: true});
    bridge["GET status"] = {listening: true, firmware: "x", up_s: 5};
    bridge["GET log"] = "";
    for (const part of ["zones", "devices", "hot_water", "apps"]) bridge["GET " + part] = () => { throw Error("asked for " + part); };
    t.draw("bridge");
    await t.pass();
    has({text: t.text()}, "Uptime");
    assert(!t.text().includes("Firmware update"));
    bridge["GET status"].updates = true; /* it is updated all the same */
    t.expire();
    await t.pass();
    t.draw("bridge"); /* the page reads the home at most every 2 seconds */
    has({text: t.text()}, "Select an update file");
    /* While a new firmware is on trial it does not restart. */
    bridge["GET status"].trial = true;
    t.expire();
    await t.pass();
    t.draw("log");
    ids.list.all().find(n => n.textContent === "Stop monitoring").onclick();
    has({text: t.said()}, "Try again in a minute");
    is(sent, []);
    delete bridge["GET status"].trial;
    t.expire();
    await t.pass();
    t.draw("log");
    answers = ["yes"];
    ids.list.all().find(n => n.textContent === "Stop monitoring").onclick();
    await new Promise(r => setTimeout(r, 40));
    is([sent, t.said()], [['PATCH bridge {"listening":false}'], "Saved"]);
  }
};
process.on("unhandledRejection", e => { console.error(e); process.exit(1); });
(async () => {
  for (const [name, test] of Object.entries(TESTS)) await test().catch(e => { console.error("test_page_zones, " + name + ":"); throw e; });
  console.log("test_page_zones: passed");
  process.exit(0);
})().catch(e => { console.error(e); process.exit(1); });
