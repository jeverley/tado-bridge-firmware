/* The page's joiner() and redact() (bridge/config/config.html). With a file it joins that log, and
 * prints it: `node test_log_join.js [log [redact]]`. */
const fs = require("fs"), path = require("path"), assert = require("assert");
const page = fs.readFileSync(path.join(__dirname, "../../bridge/config/config.html"), "utf8");
const cut = name => {
  const from = page.indexOf("function " + name + "("), to = page.indexOf("\n}\n", from);
  assert(from > 0 && to > from, name);
  return page.slice(from, to + 3);
};
const {joiner, redact} = new Function(cut("joiner") + cut("redact") + "return {joiner, redact};")();
const join = text => {
  const j = joiner();
  j.add(text);
  return j.lines(1e9);
};

if (process.argv[2]) {
  const all = join(fs.readFileSync(process.argv[2], "utf8")).join("\n");
  console.log(process.argv[3] ? redact(all) : all);
} else {
  const T = s => "2026-12-27 14:02:" + String(s).padStart(2, "0") + ".40  ";
  const is = (a, b) => assert.deepStrictEqual(a, b);
  is(join(T(1) + "a-1 > bridge  CON GET x\n"), [T(1) + "a-1 > bridge  CON GET x"]);
  /* Two at once, each in its place. */
  is(join([T(1) + "part 7 96/200|bridge > a-1  ACK  5000=42", T(2) + "part 8 90/100|bridge > b-2 (by the bridge)  ACK  5001=",
    T(3) + "a-1 > bridge  RST", T(4) + "part 7 192/200|43", T(5) + "part 8 100/100|01 0162=02", T(6) + "part 7 200/200| 0162=01"].join("\n")),
    [T(1) + "bridge > a-1  ACK  5000=4243 0162=01", T(2) + "bridge > b-2 (by the bridge)  ACK  5001=01 0162=02", T(3) + "a-1 > bridge  RST"]);
  /* The end is missing, then its number is used again. The beginning is missing. */
  is(join([T(1) + "part 7 96/200|bridge > a-1  ACK  50", T(2) + "part 7 96/100|bridge > a-1  ACK  60", T(3) + "part 7 100/100|61", T(4) + "part 9 100/100|4242"].join("\n")),
    [T(1) + "bridge > a-1  ACK  50 (incomplete)", T(2) + "bridge > a-1  ACK  6061"]);
  /* Sent again within a minute, whole and in parts, and later. */
  is(join([T(1), T(9), T(59)].map(t => t + "a-1 > bridge  x").join("\n") + "\n2026-12-27 14:04:00.00  a-1 > bridge  x"),
    [T(1) + "a-1 > bridge  x", "2026-12-27 14:04:00.00  a-1 > bridge  x"]);
  is(join(["+1.00  part 1 5/9|a-1 > b  x", "+1.10  part 1 9/9|y", "+2.00  part 2 5/9|a-1 > b  x", "+2.10  part 2 9/9|y", "+70.00  a-1 > b  xy"].join("\n")),
    ["+1.00  a-1 > b  xy", "+70.00  a-1 > b  xy"]);
  is(join("+1.00  a-1 > b  x\n" + T(1) + "a-1 > b  x").length, 2);
  /* A page that goes on with what comes next. */
  const j = joiner();
  j.add("+1.00  part 1 5/9|a-1 > b  x\n");
  is(j.lines(9), ["+1.00  a-1 > b  x (incomplete)"]);
  j.add("+1.10  part 1 9/9|y\n");
  is(j.lines(9), ["+1.00  a-1 > b  xy"]);
  const hex = s => Buffer.from(s).toString("hex");
  is(redact("CON PUT d/VA0123456789/sen 0260=VA9876543210\nGET h/424242/z/1/act?s=RU1234567890 7000=00" + hex("VA0123456789") + "01\nraw=" + hex("VA9876543210")),
    "CON PUT d/VA-1/sen 0260=VA-2\nGET h/*/z/1/act?s=RU-1 7000=00(VA-1)01\nraw=(VA-2)");
  is(redact("valve-3f21 > bridge  PUT mid=1a2b 0162=0b3a 5000=4242424242"), "valve-3f21 > bridge  PUT mid=1a2b 0162=0b3a 5000=4242424242");
  /* Escaped, in lower case, with a later letter, and pieces next to something that is missing. */
  const V = "VA0123456789", all = s => redact("PUT d/" + V + "/sen  1=01\n" + s).split("\n").slice(1).join("\n");
  is(all("GET a?id%3a" + V + "&b=va0123456789"), "GET a?id%3aVA-1&b=VA-1");
  is(all("raw=" + hex("va0123456789") + " 5000=01" + hex("RU01234567A9")), "raw=(VA-1) 5000=01(RU-1)");
  for (let n = 3; n < 11; n++) {
    is(all("raw=0102" + hex(V.slice(0, n)) + " (incomplete)"), "raw=0102(serial?) (incomplete)");
    is(all(" 5000=02" + hex(V.slice(0, n)) + "(hidden[4])42"), " 5000=02(serial?)(hidden[4])42");
  }
  is(all("raw=" + hex(V.slice(4)) + "0142"), "raw=(serial?)0142");
  is(redact("GET h/424242/z  5000=" + hex("424242") + "01 5001=0006793201\nGET x?h=424242\nGET a%2fh%2f424242"),
    "GET h/*/z  5000=(*)01 5001=(*)01\nGET x?h=*\nGET a%2fh%2f*");
  /* All in one value, whatever comes before it. */
  const H = "GET h/424242/x\n", after = s => redact(H + s).slice(H.length - 5);
  is(after("raw=" + hex("h/424242/d/" + V + "/sen")), "raw=682f(*)2f642f(VA-1)2f73656e");
  is(after(" 5000=0006793201" + hex(V)), " 5000=(*)01(VA-1)");
  is(after("raw=" + hex("424242") + "01" + hex(V.slice(0, 9)) + " (incomplete)"), "raw=(*)01(serial?) (incomplete)");
  is(after("raw=" + hex(V + "RU9876543210")), "raw=(VA-1)(RU-1)");
  is(after("raw=" + hex(V + "424242")), "raw=(VA-1)(*)");
  is(after("raw=" + hex(V) + "5001"), "raw=(VA-1)5001");
  is(after("raw=" + hex(V + "VA0123") + " (incomplete)"), "raw=(VA-1)(serial?) (incomplete)");
  const ten = Array.from({length: 10}, (_, i) => "VA012345678" + i);
  is(redact(ten.join(" ") + "\nraw=" + hex(ten[9]) + "01" + hex(V.slice(0, 9)) + "(hidden[3])").split("\n")[1], "raw=(VA-10)01(serial?)(hidden[3])");
  for (const end of [" (ends inside a tag)", " cut"]) is(all(" 5000=0102" + hex(V.slice(0, 7)) + end), " 5000=0102(serial?)" + end);
  for (const same of [" 0162=ab1234567890", "  mid=0001 tok=cd0123456789", " 5000=01(hidden[4])ab1234567890"]) is(all(same), same);
  /* Two that ask at once get one answer, and a gap in a long log is no trouble. */
  (async () => {
    const from = page.indexOf("let hearing"), to = page.indexOf("\n}\n", from) + 3;
    const {hear, state} = new Function("joiner", "readLog", "let before = [], log = joiner(), logFrom = -1, logTo = -1;" + page.slice(from, to)
      + "return {hear, state: () => ({before, lines: log.lines(1e9), logTo})};")(joiner, async path => {
      await new Promise(r => setTimeout(r, 1));
      return answers[path];
    });
    const answers = {log: {at: 0, text: "+1.00  a > b  x\n"}, "log/16": {at: 16, text: "+2.00  a > b  y\n"}};
    is(await Promise.all([hear(), hear()]), [true, true]);
    await Promise.all([hear(), hear(), hear()]);
    is(state(), {before: [], lines: ["+1.00  a > b  x", "+2.00  a > b  y"], logTo: 32});
    const long = Array.from({length: 300000}, (_, i) => "+3.00  a > b  " + i + "\n").join("");
    answers["log/32"] = {at: 32, text: long};
    answers["log/" + (32 + long.length)] = {at: 1e8, text: "+4.00  a > b  z\n"};
    await hear();
    await hear();
    is(state().before.length, 300003);
    is(state().lines, ["+4.00  a > b  z"]);
    console.log("test_log_join: hear passed");
  })().catch(e => { console.error(e); process.exit(1); });
  for (let i = 0; i < 20000; i++) { /* anything at all */
    joiner().add(Array.from({length: 40}, () => "part 1/2|>\n +a"[Math.random() * 14 | 0]).join(""));
  }
  console.log("test_log_join: passed");
}
