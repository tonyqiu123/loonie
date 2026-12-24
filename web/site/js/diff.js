// Lines two versions of a listing up, so that a pass can show what it changed.

const kMaxCells = 4_000_000;

// Returns [{row, state}] in reading order. `state` is "same", "gone" (only in
// `before`) or "new" (only in `after`). `key` turns a row into the text to compare.
export function diff(before, after, key) {
  const a = before.map(key);
  const b = after.map(key);
  let start = 0;
  while (start < a.length && start < b.length && a[start] === b[start]) ++start;
  let endA = a.length;
  let endB = b.length;
  while (endA > start && endB > start && a[endA - 1] === b[endB - 1]) {
    --endA;
    --endB;
  }

  const rows = after.slice(0, start).map((row) => ({ row, state: "same" }));
  rows.push(...middle(a, b, before, after, start, endA, endB));
  rows.push(...after.slice(endB).map((row) => ({ row, state: "same" })));
  return rows;
}

// The longest common subsequence of the part that differs.
function middle(a, b, before, after, start, endA, endB) {
  const height = endA - start;
  const width = endB - start;
  if (height * width > kMaxCells) {
    return after.slice(start, endB).map((row) => ({ row, state: "new" }));
  }
  // longest[i * (width + 1) + j]: how much a[i..] and b[j..] have in common.
  const longest = new Uint16Array((height + 1) * (width + 1));
  const at = (i, j) => i * (width + 1) + j;
  for (let i = height - 1; i >= 0; --i) {
    for (let j = width - 1; j >= 0; --j) {
      longest[at(i, j)] =
        a[start + i] === b[start + j]
          ? longest[at(i + 1, j + 1)] + 1
          : Math.max(longest[at(i + 1, j)], longest[at(i, j + 1)]);
    }
  }
  const rows = [];
  let i = 0;
  let j = 0;
  while (i < height || j < width) {
    if (i < height && j < width && a[start + i] === b[start + j]) {
      rows.push({ row: after[start + j], state: "same" });
      ++i;
      ++j;
    } else if (i < height && (j === width || longest[at(i + 1, j)] >= longest[at(i, j + 1)])) {
      rows.push({ row: before[start + i++], state: "gone" });
    } else {
      rows.push({ row: after[start + j++], state: "new" });
    }
  }
  return rows;
}
