// Builds a long string one character at a time and scans it, a hundred times.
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

let count = 0;
for (let i = 0; i < 100; i++) count += countLetter(build(1000000), "c");
console.log(count);
