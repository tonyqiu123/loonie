// Positions. The compiler counts bytes, the page counts characters.

const encoder = new TextEncoder();

// The index in `line` of a byte column, which counts from 1.
function indexOfColumn(line, byteColumn) {
  let bytes = 1;
  let index = 0;
  for (const character of line) {
    if (bytes >= byteColumn) break;
    bytes += encoder.encode(character).length;
    index += character.length;
  }
  return index;
}

// Cuts a line at a [line, column, length] range: what is before it, and what is in it.
// A range never leaves its line. An empty one, such as the end of the file, gets a blank.
export function cutAt(line, [, column, length]) {
  const start = indexOfColumn(line, column);
  const end = indexOfColumn(line, column + length);
  return { before: line.slice(0, start), inside: line.slice(start, end) || " " };
}

// The program as part of a link: compressed, then base64 without + and /.
export async function pack(text) {
  const stream = new Blob([text]).stream().pipeThrough(new CompressionStream("deflate-raw"));
  const bytes = new Uint8Array(await new Response(stream).arrayBuffer());
  return btoa(String.fromCharCode(...bytes)).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}

export async function unpack(packed) {
  const binary = atob(packed.replace(/-/g, "+").replace(/_/g, "/"));
  const bytes = Uint8Array.from(binary, (c) => c.charCodeAt(0));
  const stream = new Blob([bytes]).stream().pipeThrough(new DecompressionStream("deflate-raw"));
  return new Response(stream).text();
}
