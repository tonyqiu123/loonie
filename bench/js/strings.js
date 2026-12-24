// Builds a long string one character at a time, then scans it.
function build(n) {
  const letters = "abcdefghij";
  let text = "";
  for (let i = 0; i < n; i++) text += letters[i % 10];
  return text;
}

function countLetter(text, letter) {
  let count = 0;
  for (let i = 0; i < text.length; i++) {
    if (text[i] === letter) count++;
  }
  return count;
}

console.log(countLetter(build(200000), "c"));
