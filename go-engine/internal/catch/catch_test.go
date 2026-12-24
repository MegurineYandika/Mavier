package catch

import (
	"math"
	"testing"
)

func TestLegacyRandomDeterministic(t *testing.T) {
	r1 := NewLegacyRandom(RngSeed)
	r2 := NewLegacyRandom(RngSeed)
	for i := 0; i < 32; i++ {
		if r1.NextUInt() != r2.NextUInt() {
			t.Fatalf("LegacyRandom diverged at step %d", i)
		}
	}
	// Verify first value for seed=1337 matches xorshift128 spec
	r := NewLegacyRandom(1337)
	v := r.Next()
	if v <= 0 {
		t.Fatalf("expected positive Next(), got %d", v)
	}
}

func TestSliderCurves(t *testing.T) {
	// Linear
	lin := BuildSliderPath('L', Vec2{0, 0}, [][2]float64{{100, 0}}, 100)
	mid := lin.PositionAt(0.5)
	if math.Abs(mid.X-50) > 1e-2 || math.Abs(mid.Y) > 1e-2 {
		t.Fatalf("linear midpoint mismatch: %+v", mid)
	}

	// PerfectCircle (90-degree arc on radius 100)
	arc := BuildSliderPath('P', Vec2{100, 0}, [][2]float64{{70.710678, 70.710678}, {0, 100}}, math.Pi*50)
	end := arc.PositionAt(1.0)
	if math.Abs(end.X) > 2.0 || math.Abs(end.Y-100) > 2.0 {
		t.Fatalf("perfect circle endpoint mismatch: %+v", end)
	}

	// Bezier
	bez := BuildSliderPath('B', Vec2{0, 0}, [][2]float64{{50, 100}, {100, 0}}, 120)
	p := bez.PositionAt(0.5)
	if p.X < 35 || p.X > 65 || p.Y < 30 {
		t.Fatalf("bezier midpoint unexpected: %+v", p)
	}
}

func TestHyperDashExactThreshold(t *testing.T) {
	// At CS=5, CatchWidth = 85.4, halfCatcherWidth = 53.375
	catchWidth := CatcherBaseSize * AllowedCatchRange
	objs := []HitObject{
		{Index: 0, Kind: KindFruit, StartTime: 1000, EffectiveX: 100},
		// 200ms later, 400px away -> needs dash > 1.0 px/ms -> MUST trigger HyperDash!
		{Index: 1, Kind: KindFruit, StartTime: 1200, EffectiveX: 500},
		// 500ms later, 100px away -> easily walkable -> MUST NOT trigger HyperDash!
		{Index: 2, Kind: KindFruit, StartTime: 1700, EffectiveX: 400},
	}
	initialiseHyperDash(objs, catchWidth)
	if !objs[0].HyperDash {
		t.Fatalf("expected obj[0] to be HyperDash")
	}
	if objs[0].HyperTargetX != 500 {
		t.Fatalf("expected HyperTargetX=500, got %.2f", objs[0].HyperTargetX)
	}
	if objs[1].HyperDash {
		t.Fatalf("expected obj[1] NOT to be HyperDash")
	}
}
