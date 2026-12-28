/* How the config page reads the listener's log: hearOnce() and what is around it (bridge/config/config.html). */
const fs = require("fs"), path = require("path"), assert = require("assert");
const page = fs.readFileSync(path.join(__dirname, "../../bridge/config/config.html"), "utf8");
const is = (a, b) => assert.deepStrictEqual(a, b);
const from = page.indexOf("let hearing"), to = page.indexOf("\n}\n", from) + 3;
assert(from > 0 && to > from);
(async () => {
  const answers = {log: {at: 100, text: "a\n"}, "log/102": {at: 102, text: "b\nc\n"}, "log/106": {at: 106, text: ""}};
  const {hear, state} = new Function("readLog", "let lines = [], whole = 0, logFrom = -1, logTo = -1;" + page.slice(from, to)
    + "return {hear, state: () => ({lines, whole, logFrom, logTo})};")(async path => {
    await new Promise(r => setTimeout(r, 1));
    return answers[path];
  });
  /* Two that ask at once get one answer. */
  is(await Promise.all([hear(), hear()]), [true, true]);
  await Promise.all([hear(), hear(), hear()]);
  is(await hear(), false);
  is(state(), {lines: ["a", "b", "c"], whole: 0, logFrom: 100, logTo: 106});
  /* A long log, and then a gap. */
  const long = "x\n".repeat(300000);
  answers["log/106"] = {at: 106, text: long};
  answers["log/" + (106 + long.length)] = {at: 1e8, text: "z\n"};
  await hear();
  await hear();
  const now = state();
  is([now.lines.length, now.whole, now.logFrom, now.logTo], [300005, 300004, 1e8, 1e8 + 2]);
  is(now.lines.slice(-2), ["(Log interrupted. Some messages are missing.)", "z"]);
  console.log("test_log_page: passed");
})().catch(e => { console.error(e); process.exit(1); });
