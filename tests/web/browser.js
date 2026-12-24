// Uses the finished page like a reader would. browser.py runs this inside a WebKit
// view and prints what it returns: one line per check.

const results = [];
const find = (selector) => document.querySelector(selector);
const text = (selector) => find(selector)?.textContent ?? "";

async function until(what, condition) {
  for (let i = 0; i < 200; ++i) {
    if (condition()) {
      results.push(`ok      ${what}`);
      return;
    }
    await new Promise((done) => setTimeout(done, 50));
  }
  results.push(`FAILED  ${what}`);
}

function type(source) {
  const input = find("#editor textarea");
  input.focus();
  input.value = source;
  input.dispatchEvent(new Event("input", { bubbles: true }));
}

function moveMouse(target, x, y) {
  target.dispatchEvent(new PointerEvent("pointermove", { bubbles: true, pointerType: "mouse", clientX: x, clientY: y }));
}

await until("the compiler loads and explains the example", () => /^All stages took/.test(text("#compile-time")));
await until("the example runs", () => /^Finished in/.test(text("#run-state")) && text("#output").includes("trade 0 vwap 101.5"));

type("let a = 1;\nlet b = a + 2;\nprint(a + b);\nprint(b +);\n");
await until("a mistake is marked where it is", () =>
  text(".inline-error") === "expected an expression, found ')'" && find(".gutter .bad")?.textContent === "4");
await until("the mark covers the mistake", () => text(".marks.errors i") === ")");
await until("the stages behind the mistake are dimmed", () => find("#stage").classList.contains("stale"));

type("let a = clock();\nlet b = a + 2.0;\nprint(b);\n");
await until("the mistake is gone after it is fixed", () => !find(".inline-error") && /^All stages/.test(text("#compile-time")));
results.push(`        ${text("#compile-time")}`);
const line = find(".gutter").children[1].getBoundingClientRect();
moveMouse(find("#editor textarea"), line.right + 40, line.top + 5);
await until("pointing at a line marks its bytecode", () => {
  const rows = [...document.querySelectorAll("#stage .row.on")];
  return rows.length > 0 && rows.every((row) => row.dataset.line === "2");
});
const row = [...document.querySelectorAll("#stage .row")].find((r) => r.textContent.includes("ADD_F"));
moveMouse(row, 0, 0);
await until("pointing at an instruction marks its source", () =>
  find(".marks.pointer i") && text("#peek").startsWith("Line 2, reads r"));

find("[data-stage=tree]").click();
await until("the tree opens", () => text("#stage").includes("Let b"));
find("[data-version='1']").click();
await until("a pass can be picked", () => find("[data-version='1']").getAttribute("aria-pressed") === "true");

find("[data-stage=ir]").click();
await until("the SSA form opens", () => text("#stage").includes("fadd"));
const value = [...document.querySelectorAll("#stage .row")].find((r) => r.textContent.includes("fadd")).querySelector(".result [data-name]");
moveMouse(value, 0, 0);
await until("pointing at a value marks its uses", () => {
  const marked = [...document.querySelectorAll("#stage .named")];
  return marked.length > 1 && marked.every((mark) => mark.textContent === value.textContent);
});
find("[data-stage=assembly]").click();
await until("the assembly opens", () => text("#stage").includes("addsd") && find("#show-changes").closest("label").hidden);

type("assert(clock() > 0.0, \"time\");\n");
await until("a call of a library function has native code", () =>
  !find(".inline-error") && !find("[data-stage=assembly]").disabled && text("#stage").includes("loonie_library"));

type("while true { print(\"again\"); }\n");
find("#run").click();
await until("an endless loop shows output and is stopped", () => /^Stopped after/.test(text("#run-state")));
type("print(6 * 7);\n");
find("#run").click();
// The output comes before the message that the program has ended. A click in between is on Stop.
await until("programs run again after that", () => text("#output") === "42\n" && text("#run") === "Run");

type("fn f(n: int) -> int { return f(n + 1); }\nprint(f(0));\n");
find("#run").click();
await until("a run-time error shows its stack trace", () => text("#output").includes("stack trace, most recent call first"));

const setClipboard = (writeText) => Object.defineProperty(navigator, "clipboard", { configurable: true, value: { writeText } });
let copied = "";
setClipboard(async (link) => { copied = link; });
find("#share").click();
await until("the link is copied and says so", () => copied === location.href && location.hash.startsWith("#code=") && text("#share") === "Link copied");
setClipboard(async () => { throw new Error("refused"); });
find("#share").click();
await until("a refused copy shows the link, selected", () => {
  const field = find("#link-box input");
  return !find("#link-box").hidden && field.value === location.href && field.selectionEnd === field.value.length;
});

const picker = find("#example");
function openExample(id) {
  picker.value = id;
  picker.dispatchEvent(new Event("change", { bubbles: true }));
}
// The longest example. The page has to keep up with somebody who types in it.
openExample("chess");
await until("a program of 300 lines opens and runs", () =>
  text("#output").includes("castling: 2039 games of length 2") && text("#stage").includes("Board.moves"));
const chess = find("#editor textarea").value;
const before = performance.now();
type(chess + "print(\"typed here\");\n");
await until("its stages follow the typing", () => text("#stage").includes("typed here"));
results.push(`        after ${Math.round(performance.now() - before)} ms`);

openExample("mandelbrot");
await until("another example opens and runs", () => text("#output").split("\n").length > 25 && location.hash === "#mandelbrot");
await until("nothing is wider than the window", () => document.documentElement.scrollWidth <= innerWidth);

return results.join("\n");
