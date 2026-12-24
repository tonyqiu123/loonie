// Turns the Markdown of docs/ into HTML: the part of Markdown that these files use, and an
// error for what it does not know, so that nothing looks wrong without anyone noticing.

import { escapeHtml } from "./site/js/highlight.js";

// The same names that GitHub gives headings, so one link works in both places. The error
// codes are linked from error messages, and get a short name: "E301: a wrong type" is #e301.
export function slug(heading) {
  const code = heading.match(/^(E\d+): /);
  if (code) return code[1].toLowerCase();
  return heading.toLowerCase().replace(/[^\p{L}\p{N} _-]/gu, "").replace(/ /g, "-");
}

// Text inside a paragraph. `link` gives the address on the website for one in the file.
function inline(text, link) {
  const parts = [];
  // What is finished is put aside, so that nothing looks for markup inside of it.
  const keep = (html) => `\u0000${parts.push(html) - 1}\u0000`;
  const marked = escapeHtml(text)
    .replace(/`([^`]+)`/g, (_, code) => keep(`<code>${code}</code>`))
    .replace(/!\[([^\]]*)\]\(([^)]+)\)/g, (_, alt, target) => keep(`<img src="${link(target)}" alt="${alt}">`))
    .replace(/\[([^\]]+)\]\(([^)]+)\)/g, (_, label, target) => `${keep(`<a href="${link(target)}">`)}${label}${keep("</a>")}`)
    .replace(/\*\*([^*]+)\*\*/g, "<strong>$1</strong>");
  let html = marked;
  while (html.includes("\u0000")) html = html.replace(/\u0000(\d+)\u0000/g, (_, index) => parts[index]);
  return html;
}

const cells = (line) =>
  line.trim().replace(/^\||\|$/g, "").split(/(?<!\\)\|/).map((cell) => cell.trim().replaceAll("\\|", "|"));

// `code(language, text, next)` draws a block of code. `next` is the block right behind it,
// or null; returning { html, used: true } takes both.
export function renderMarkdown(source, { link = (target) => target, code }) {
  const lines = source.replace(/\n+$/, "").split("\n");
  const headings = [];
  const html = [];
  let at = 0;

  const blank = () => at < lines.length && lines[at].trim() === "";
  const fence = () => {
    const language = lines[at].slice(3).trim();
    const end = lines.indexOf("```", at + 1);
    if (end < 0) throw new Error(`the code block in line ${at + 1} does not end`);
    const text = lines.slice(at + 1, end).join("\n") + "\n";
    at = end + 1;
    return { language, text };
  };

  while (at < lines.length) {
    const line = lines[at];
    if (blank() || /^<!--.*-->$/.test(line)) {
      ++at;
    } else if (line.startsWith("```")) {
      const { language, text } = fence();
      const resume = at;
      while (blank()) ++at;
      const next = lines[at]?.startsWith("```") ? fence() : null;
      const block = code(language, text, next);
      html.push(block.html);
      if (!block.used) at = resume;
    } else if (/^#{1,4} /.test(line)) {
      const level = line.indexOf(" ");
      const text = line.slice(level + 1).trim();
      const id = slug(text.replaceAll("`", ""));
      headings.push({ level, text, id });
      html.push(`<h${level} id="${id}">${inline(text, link)}</h${level}>`);
      ++at;
    } else if (line.startsWith("|")) {
      const rows = [];
      for (; lines[at]?.startsWith("|"); ++at) rows.push(cells(lines[at]));
      const [head, , ...body] = rows;
      const row = (list, tag) => `<tr>${list.map((cell) => `<${tag}>${inline(cell, link)}</${tag}>`).join("")}</tr>`;
      html.push(`<div class="table"><table><thead>${row(head, "th")}</thead><tbody>${body.map((r) => row(r, "td")).join("")}</tbody></table></div>`);
    } else if (/^(- |\d+\. )/.test(line)) {
      const ordered = /^\d/.test(line);
      const start = /^(- |\d+\. )/;
      const items = [];
      for (; at < lines.length && (start.test(lines[at]) || /^ +\S/.test(lines[at])); ++at) {
        if (start.test(lines[at])) items.push(lines[at].replace(start, ""));
        else items[items.length - 1] += ` ${lines[at].trim()}`;
      }
      const tag = ordered ? "ol" : "ul";
      html.push(`<${tag}>${items.map((item) => `<li>${inline(item, link)}</li>`).join("")}</${tag}>`);
    } else if (/^(>|\* |<)|^ {4}/.test(line)) {
      throw new Error(`line ${at + 1} uses Markdown that web/markdown.mjs does not know: ${line}`);
    } else {
      const paragraph = [];
      for (; at < lines.length && !blank() && !/^(```|#|\||- |\d+\. )/.test(lines[at]); ++at) paragraph.push(lines[at].trim());
      html.push(`<p>${inline(paragraph.join(" "), link)}</p>`);
    }
  }
  return { html: html.join("\n"), headings };
}
