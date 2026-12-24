// Planet orbits: float arithmetic and struct fields.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

// Loonie and Python round after every operation. By default clang joins a multiplication
// and an addition into one step on arm64, which changes the last digits.
#pragma STDC FP_CONTRACT OFF

#define SOLAR_MASS 39.47841760435743
#define YEAR 365.24

typedef struct {
  double x, y, z, vx, vy, vz, mass;
} Body;

static void advance(Body* bodies, int count, double dt) {
  for (int i = 0; i < count; i++) {
    Body* a = &bodies[i];
    for (int j = i + 1; j < count; j++) {
      Body* b = &bodies[j];
      double dx = a->x - b->x;
      double dy = a->y - b->y;
      double dz = a->z - b->z;
      double squared = dx * dx + dy * dy + dz * dz;
      double mag = dt / (squared * sqrt(squared));
      a->vx = a->vx - dx * b->mass * mag;
      a->vy = a->vy - dy * b->mass * mag;
      a->vz = a->vz - dz * b->mass * mag;
      b->vx = b->vx + dx * a->mass * mag;
      b->vy = b->vy + dy * a->mass * mag;
      b->vz = b->vz + dz * a->mass * mag;
    }
  }
  for (int i = 0; i < count; i++) {
    Body* b = &bodies[i];
    b->x = b->x + dt * b->vx;
    b->y = b->y + dt * b->vy;
    b->z = b->z + dt * b->vz;
  }
}

static double energy(const Body* bodies, int count) {
  double e = 0.0;
  for (int i = 0; i < count; i++) {
    const Body* a = &bodies[i];
    e = e + 0.5 * a->mass * (a->vx * a->vx + a->vy * a->vy + a->vz * a->vz);
    for (int j = i + 1; j < count; j++) {
      const Body* b = &bodies[j];
      double dx = a->x - b->x;
      double dy = a->y - b->y;
      double dz = a->z - b->z;
      e = e - a->mass * b->mass / sqrt(dx * dx + dy * dy + dz * dz);
    }
  }
  return e;
}

static Body bodies[] = {
    {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, SOLAR_MASS},
    {4.84143144246472090, -1.16032004402742839, -0.103622044471123109,
     0.00166007664274403694 * YEAR, 0.00769901118419740425 * YEAR,
     -0.0000690460016972063023 * YEAR, 0.000954791938424326609 * SOLAR_MASS},
    {8.34336671824457987, 4.12479856412430479, -0.403523417114321381,
     -0.00276742510726411831 * YEAR, 0.00499852801234917238 * YEAR,
     0.0000230417297573763929 * YEAR, 0.000285885980666130812 * SOLAR_MASS},
    {12.8943695621391310, -15.1111514016986312, -0.223307578892655734,
     0.00296460137564761618 * YEAR, 0.00237847173959480950 * YEAR,
     -0.0000296589568540237556 * YEAR, 0.0000436624404335156298 * SOLAR_MASS},
    {15.3796971148509165, -25.9193146099879641, 0.179258772950371181,
     0.00268067772490389322 * YEAR, 0.00162824170038242295 * YEAR,
     -0.0000951592254519715870 * YEAR, 0.0000515138902046611451 * SOLAR_MASS},
};

static void offsetMomentum(Body* bodies, int count) {
  double px = 0.0, py = 0.0, pz = 0.0;
  for (int i = 0; i < count; i++) {
    px = px + bodies[i].vx * bodies[i].mass;
    py = py + bodies[i].vy * bodies[i].mass;
    pz = pz + bodies[i].vz * bodies[i].mass;
  }
  bodies[0].vx = -px / bodies[0].mass;
  bodies[0].vy = -py / bodies[0].mass;
  bodies[0].vz = -pz / bodies[0].mass;
}

int main(int argc, char** argv) {
  int steps = argc > 1 ? atoi(argv[1]) : 1500000;
  int count = sizeof bodies / sizeof bodies[0];
  offsetMomentum(bodies, count);
  printf("%.17g\n", energy(bodies, count));
  for (int i = 0; i < steps; i++) advance(bodies, count, 0.01);
  printf("%.17g\n", energy(bodies, count));
}
