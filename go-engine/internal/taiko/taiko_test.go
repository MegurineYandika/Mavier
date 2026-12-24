package taiko

import (
	"math"
	"testing"
)

func TestTaikoHitWindows(t *testing.T) {
	w5 := ComputeHitWindows(5.0)
	if w5.Great != 34.5 || w5.Ok != 79.5 || w5.Miss != 94.5 {
		t.Fatalf("OD 5 hit windows mismatch: %+v", w5)
	}
	w10 := ComputeHitWindows(10.0)
	if w10.Great != 19.5 || w10.Ok != 49.5 || w10.Miss != 69.5 {
		t.Fatalf("OD 10 hit windows mismatch: %+v", w10)
	}
}

func TestTaikoTimeRange16x9(t *testing.T) {
	tr := TimeRange(16.0 / 9.0)
	// Expected: ((16/9)*480 - 160) * 10 / 1.4 = 4952.38095...
	if math.Abs(tr-4952.38095) > 0.05 {
		t.Fatalf("16:9 TimeRange mismatch: got %.4f", tr)
	}
}
