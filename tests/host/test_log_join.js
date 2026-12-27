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
    [T(1) + "bridge > a-1  ACK  50 (the rest is missing)", T(2) + "bridge > a-1  ACK  6061"]);
  /* Sent again within a minute, whole and in parts, and later. */
  is(join([T(1), T(9), T(59)].map(t => t + "a-1 > bridge  x").join("\n") + "\n2026-12-27 14:04:00.00  a-1 > bridge  x"),
    [T(1) + "a-1 > bridge  x", "2026-12-27 14:04:00.00  a-1 > bridge  x"]);
  is(join(["+1.00  part 1 5/9|a-1 > b  x", "+1.10  part 1 9/9|y", "+2.00  part 2 5/9|a-1 > b  x", "+2.10  part 2 9/9|y", "+70.00  a-1 > b  xy"].join("\n")),
    ["+1.00  a-1 > b  xy", "+70.00  a-1 > b  xy"]);
  is(join("+1.00  a-1 > b  x\n" + T(1) + "a-1 > b  x").length, 2);
  /* A page that goes on with what comes next. */
  const j = joiner();
  j.add("+1.00  part 1 5/9|a-1 > b  x\n");
  is(j.lines(9), ["+1.00  a-1 > b  x (the rest is missing)"]);
  j.add("+1.10  part 1 9/9|y\n");
  is(j.lines(9), ["+1.00  a-1 > b  xy"]);
  const hex = s => Buffer.from(s).toString("hex");
  is(redact("CON PUT d/VA0123456789/sen 0260=VA9876543210\nGET h/424242/z/1/act?s=RU1234567890 7000=00" + hex("VA0123456789") + "01\nraw=" + hex("VA9876543210")),
    "CON PUT d/VA-1/sen 0260=VA-2\nGET h/*/z/1/act?s=RU-1 7000=00(VA-1)01\nraw=(VA-2)");
  is(redact("valve-3f21 > bridge  PUT mid=1a2b 0162=0b3a 5000=4242424242"), "valve-3f21 > bridge  PUT mid=1a2b 0162=0b3a 5000=4242424242");
  for (let i = 0; i < 20000; i++) { /* anything at all */
    joiner().add(Array.from({length: 40}, () => "part 1/2|>\n +a"[Math.random() * 14 | 0]).join(""));
  }
  console.log("test_log_join: passed");
}
