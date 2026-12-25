// The largest number of an array, and how many are above a limit: loops with an `if`.
function largest(values) {
  let best = values[0];
  for (let i = 0; i < values.length; i++) {
    if (values[i] > best) best = values[i];
  }
  return best;
}

function countAbove(values, limit) {
  let count = 0;
  for (let i = 0; i < values.length; i++) {
    if (values[i] > limit) count++;
  }
  return count;
}

const values = new Int32Array(2000);
for (let i = 0; i < values.length; i++) values[i] = (i * 7919) % 100003;
let sum = 0;
for (let round = 0; round < 60000; round++) {
  sum += largest(values) + countAbove(values, round);
  values[round % values.length]++;
}
console.log(sum);
