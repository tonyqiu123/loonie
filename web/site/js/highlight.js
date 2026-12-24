// Colors Loonie source text. It works on text that does not compile yet, so it
// recognizes tokens on its own. tests/web/page.test.mjs compares its keyword
// list with the one in src/syntax/lexer.h.

export const keywords = new Set([
  "import", "let", "const", "fn", "extern", "struct", "if", "else", "while", "for", "in", "break", "continue", "return",
  "true", "false", "enum", "match", "impl", "interface",
]);

const types = new Set(["int", "float", "bool", "char", "string", "void"]);

export function escapeHtml(text) {
  return text.replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]);
}

const span = (name, text) =>
  name && text ? `<span class="${name}">${escapeHtml(text)}</span>` : escapeHtml(text);

function wordClass(word, isCall) {
  if (keywords.has(word)) return "keyword";
  if (types.has(word)) return "type";
  if (isCall) return "call";
  // Struct names start with a capital letter by custom.
  return /^[A-Z]/.test(word) ? "type" : "";
}

// Each pattern is tried at the current position. The first that matches wins.
const patterns = [
  [/\/\/[^\n]*/y, () => "comment"],
  [/f?"(?:\\.|[^"\\\n])*"?/y, () => "string"],
  [/'(?:\\.|[^'\\\n])*'?/y, () => "string"],
  [/`[^`]*`?/y, () => "string"],
  [/0[xb][\da-fA-F_]+|\d[\d_]*(?:\.\d[\d_]*)?(?:[eE][+-]?\d+)?/y, () => "number"],
  [/[A-Za-z_]\w*/y, (word, source, end) => wordClass(word, /^\s*\(/.test(source.slice(end, end + 20)))],
  // Symbols, in runs. Braces stand alone, because one of them may end a value.
  [/[^\w/"'`{}]+|./sy, () => ""],
];

// The text of f"a {x} b" up to and including the next "{" that starts a value, or
// the closing quote.
const textPart = /(?:\\.|\{\{|\}\}|[^"\\\n{])*(?:\{|"|)/y;

// Returns HTML with the same text and the same line breaks.
export function highlight(source) {
  let html = "";
  let position = 0;
  // One entry for each f"..." around the position: how many braces are open in its value.
  const values = [];

  const take = (pattern) => {
    pattern.lastIndex = position;
    const match = pattern.exec(source);
    if (match) position = pattern.lastIndex;
    return match?.[0];
  };
  const readText = (start) => {
    const text = start + take(textPart);
    if (text.endsWith("{")) values.push(0);
    html += span("string", text);
  };

  while (position < source.length) {
    if (source.startsWith('f"', position) && !/\w/.test(source[position - 1] ?? "")) {
      position += 2;
      readText('f"');
      continue;
    }
    const next = source[position];
    if (values.length && (next === "{" || next === "}")) {
      ++position;
      if (next === "}" && values.at(-1) === 0) {
        values.pop();
        readText("}");
      } else {
        values[values.length - 1] += next === "{" ? 1 : -1;
        html += next;
      }
      continue;
    }
    for (const [pattern, name] of patterns) {
      const text = take(pattern);
      if (!text) continue;
      html += span(name(text, source, position), text);
      break;
    }
  }
  return html;
}
