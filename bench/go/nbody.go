// Planet orbits: float arithmetic and struct fields.
package main

import (
	"fmt"
	"math"
)

type Body struct{ x, y, z, vx, vy, vz, mass float64 }

// Go may join a multiplication and an addition into one step on arm64, which changes the
// last digits. The conversions to float64 ask for a rounding after every operation, like
// the other languages have.

func advance(bodies []Body, dt float64) {
	for i := range bodies {
		a := &bodies[i]
		for j := i + 1; j < len(bodies); j++ {
			b := &bodies[j]
			dx := a.x - b.x
			dy := a.y - b.y
			dz := a.z - b.z
			squared := float64(dx*dx) + float64(dy*dy) + float64(dz*dz)
			mag := dt / float64(squared*math.Sqrt(squared))
			a.vx -= float64(dx * b.mass * mag)
			a.vy -= float64(dy * b.mass * mag)
			a.vz -= float64(dz * b.mass * mag)
			b.vx += float64(dx * a.mass * mag)
			b.vy += float64(dy * a.mass * mag)
			b.vz += float64(dz * a.mass * mag)
		}
	}
	for i := range bodies {
		b := &bodies[i]
		b.x += float64(dt * b.vx)
		b.y += float64(dt * b.vy)
		b.z += float64(dt * b.vz)
	}
}

func energy(bodies []Body) float64 {
	e := 0.0
	for i := range bodies {
		a := &bodies[i]
		e += float64(0.5 * a.mass * (float64(a.vx*a.vx) + float64(a.vy*a.vy) + float64(a.vz*a.vz)))
		for j := i + 1; j < len(bodies); j++ {
			b := &bodies[j]
			dx := a.x - b.x
			dy := a.y - b.y
			dz := a.z - b.z
			e -= a.mass * b.mass / math.Sqrt(float64(dx*dx)+float64(dy*dy)+float64(dz*dz))
		}
	}
	return e
}

func planets() []Body {
	// Variables, because Go computes with constants more precisely than with floats.
	solarMass := 39.47841760435743
	year := 365.24
	return []Body{
		{0.0, 0.0, 0.0, 0.0, 0.0, 0.0, solarMass},
		{4.84143144246472090, -1.16032004402742839, -0.103622044471123109,
			0.00166007664274403694 * year, 0.00769901118419740425 * year,
			-0.0000690460016972063023 * year, 0.000954791938424326609 * solarMass},
		{8.34336671824457987, 4.12479856412430479, -0.403523417114321381,
			-0.00276742510726411831 * year, 0.00499852801234917238 * year,
			0.0000230417297573763929 * year, 0.000285885980666130812 * solarMass},
		{12.8943695621391310, -15.1111514016986312, -0.223307578892655734,
			0.00296460137564761618 * year, 0.00237847173959480950 * year,
			-0.0000296589568540237556 * year, 0.0000436624404335156298 * solarMass},
		{15.3796971148509165, -25.9193146099879641, 0.179258772950371181,
			0.00268067772490389322 * year, 0.00162824170038242295 * year,
			-0.0000951592254519715870 * year, 0.0000515138902046611451 * solarMass},
	}
}

func offsetMomentum(bodies []Body) {
	px, py, pz := 0.0, 0.0, 0.0
	for _, b := range bodies {
		px += float64(b.vx * b.mass)
		py += float64(b.vy * b.mass)
		pz += float64(b.vz * b.mass)
	}
	sun := &bodies[0]
	sun.vx = -px / sun.mass
	sun.vy = -py / sun.mass
	sun.vz = -pz / sun.mass
}

func main() {
	bodies := planets()
	offsetMomentum(bodies)
	fmt.Println(energy(bodies))
	for step := 0; step < 1500000; step++ {
		advance(bodies, 0.01)
	}
	fmt.Println(energy(bodies))
}
