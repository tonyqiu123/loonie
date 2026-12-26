// Buyers and sellers with a limit price, first come first served at each price.
#include <stdio.h>
#include <stdlib.h>

typedef struct { long *head, *tail, *amount; } Side;
enum { prices = 1024, orders = 1500000 };
long *next, *left;
Side* side() {
  Side* s = malloc(sizeof(Side));
  s->head = calloc(prices, 8); s->tail = calloc(prices, 8); s->amount = calloc(prices, 8);
  return s;
}
void add(Side* book, long price, long order, long amount) {
  left[order] = amount;
  if (book->head[price] == 0) book->head[price] = order; else next[book->tail[price]] = order;
  book->tail[price] = order;
  book->amount[price] += amount;
}
long fill(Side* book, long price, long amount) {
  long taken = 0;
  while (taken < amount && book->head[price] != 0) {
    long order = book->head[price], part = amount - taken;
    if (left[order] < part) part = left[order];
    left[order] -= part;
    taken += part;
    if (left[order] == 0) book->head[price] = next[order];
  }
  book->amount[price] -= taken;
  return taken;
}
int main() {
  next = calloc(orders + 1, 8); left = calloc(orders + 1, 8);
  Side *buys = side(), *sells = side();
  long lowestSell = prices, highestBuy = -1, seed = 11, volume = 0, turnover = 0;
  for (long order = 1; order < orders + 1; order++) {
    seed = (seed * 1103515245 + 12345) & 2147483647;
    long amount = (seed >> 7) % 100 + 1, price = 412 + (seed >> 12) % 200;
    if ((seed >> 25) % 2 == 0) {
      while (amount > 0 && lowestSell <= price) {
        long taken = fill(sells, lowestSell, amount);
        amount -= taken; volume += taken; turnover += taken * lowestSell;
        while (lowestSell < prices && sells->amount[lowestSell] == 0) lowestSell++;
      }
      if (amount > 0) {
        add(buys, price, order, amount);
        if (price > highestBuy) highestBuy = price;
      }
    } else {
      while (amount > 0 && highestBuy >= price) {
        long taken = fill(buys, highestBuy, amount);
        amount -= taken; volume += taken; turnover += taken * highestBuy;
        while (highestBuy >= 0 && buys->amount[highestBuy] == 0) highestBuy--;
      }
      if (amount > 0) {
        add(sells, price, order, amount);
        if (price < lowestSell) lowestSell = price;
      }
    }
  }
  printf("%ld %ld %ld %ld\n", volume, turnover, highestBuy, lowestSell);
}
