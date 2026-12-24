package catch

import "math"

type Vec2 struct {
	X, Y float64
}

func (a Vec2) Add(b Vec2) Vec2      { return Vec2{a.X + b.X, a.Y + b.Y} }
func (a Vec2) Sub(b Vec2) Vec2      { return Vec2{a.X - b.X, a.Y - b.Y} }
func (a Vec2) Mul(s float64) Vec2   { return Vec2{a.X * s, a.Y * s} }
func (a Vec2) Len() float64         { return math.Hypot(a.X, a.Y) }
func (a Vec2) Dist(b Vec2) float64  { return a.Sub(b).Len() }

type SliderPath struct {
	Points      []Vec2
	CumLength   []float64
	TotalLength float64
	ExpectedLen float64
}

func BuildSliderPath(curveType byte, start Vec2, ctrl [][2]float64, expectedLen float64) SliderPath {
	pts := make([]Vec2, 0, len(ctrl)+1)
	pts = append(pts, start)
	for _, c := range ctrl {
		pts = append(pts, Vec2{c[0], c[1]})
	}

	var poly []Vec2
	switch curveType {
	case 'L':
		poly = pts
	case 'P':
		if len(pts) == 3 {
			if arc, ok := approximateCircularArc(pts[0], pts[1], pts[2]); ok {
				poly = arc
			} else {
				poly = approximateMultiBezier(pts)
			}
		} else {
			poly = approximateMultiBezier(pts)
		}
	case 'C':
		poly = approximateCatmull(pts)
	default: // 'B' or fallback
		poly = approximateMultiBezier(pts)
	}
	if len(poly) == 0 {
		poly = []Vec2{start}
	}

	cum := make([]float64, len(poly))
	total := 0.0
	for i := 1; i < len(poly); i++ {
		total += poly[i].Dist(poly[i-1])
		cum[i] = total
	}
	if expectedLen <= 0 {
		expectedLen = total
	}
	return SliderPath{
		Points:      poly,
		CumLength:   cum,
		TotalLength: total,
		ExpectedLen: expectedLen,
	}
}

// PositionAt returns the position at progress in [0, 1] along ExpectedLen.
func (sp *SliderPath) PositionAt(progress float64) Vec2 {
	if len(sp.Points) == 0 {
		return Vec2{}
	}
	if len(sp.Points) == 1 || sp.TotalLength <= 1e-6 {
		return sp.Points[0]
	}
	if progress < 0 {
		progress = 0
	} else if progress > 1 {
		progress = 1
	}
	d := progress * sp.ExpectedLen
	if d >= sp.TotalLength {
		return sp.Points[len(sp.Points)-1]
	}
	// Binary search CumLength
	lo, hi := 0, len(sp.CumLength)-1
	for lo < hi {
		mid := (lo + hi) / 2
		if sp.CumLength[mid] < d {
			lo = mid + 1
		} else {
			hi = mid
		}
	}
	if lo == 0 {
		return sp.Points[0]
	}
	l0 := sp.CumLength[lo-1]
	l1 := sp.CumLength[lo]
	seg := l1 - l0
	if seg <= 1e-9 {
		return sp.Points[lo]
	}
	t := (d - l0) / seg
	p0, p1 := sp.Points[lo-1], sp.Points[lo]
	return Vec2{p0.X + (p1.X-p0.X)*t, p0.Y + (p1.Y-p0.Y)*t}
}

func approximateMultiBezier(pts []Vec2) []Vec2 {
	var out []Vec2
	start := 0
	for i := 0; i < len(pts); i++ {
		isLast := i == len(pts)-1
		isDup := !isLast && pts[i].Dist(pts[i+1]) < 1e-4
		if isDup || isLast {
			seg := pts[start : i+1]
			sub := approximateBezierSegment(seg)
			if len(out) > 0 && len(sub) > 0 {
				sub = sub[1:]
			}
			out = append(out, sub...)
			start = i + 1
		}
	}
	return out
}

func approximateBezierSegment(pts []Vec2) []Vec2 {
	n := len(pts)
	if n <= 2 {
		return append([]Vec2(nil), pts...)
	}
	// Estimate curve length to pick clean subdivision count
	chord := 0.0
	for i := 1; i < n; i++ {
		chord += pts[i].Dist(pts[i-1])
	}
	steps := int(math.Ceil(chord / 4.0))
	if steps < 8 {
		steps = 8
	}
	if steps > 512 {
		steps = 512
	}
	buf := make([]Vec2, n)
	out := make([]Vec2, 0, steps+1)
	for s := 0; s <= steps; s++ {
		t := float64(s) / float64(steps)
		copy(buf, pts)
		for k := n - 1; k >= 1; k-- {
			for i := 0; i < k; i++ {
				buf[i].X += (buf[i+1].X - buf[i].X) * t
				buf[i].Y += (buf[i+1].Y - buf[i].Y) * t
			}
		}
		out = append(out, buf[0])
	}
	return out
}

func approximateCircularArc(a, b, c Vec2) ([]Vec2, bool) {
	aSq := b.Sub(c).X*b.Sub(c).X + b.Sub(c).Y*b.Sub(c).Y
	bSq := a.Sub(c).X*a.Sub(c).X + a.Sub(c).Y*a.Sub(c).Y
	cSq := a.Sub(b).X*a.Sub(b).X + a.Sub(b).Y*a.Sub(b).Y
	if aSq < 1e-6 || bSq < 1e-6 || cSq < 1e-6 {
		return nil, false
	}
	s := aSq * (bSq + cSq - aSq)
	t := bSq * (aSq + cSq - bSq)
	u := cSq * (aSq + bSq - cSq)
	sum := s + t + u
	if math.Abs(sum) < 1e-6 {
		return nil, false
	}
	center := Vec2{
		X: (s*a.X + t*b.X + u*c.X) / sum,
		Y: (s*a.Y + t*b.Y + u*c.Y) / sum,
	}
	dA := a.Sub(center)
	dC := c.Sub(center)
	r := dA.Len()
	if r < 1e-3 || r > 1e6 {
		return nil, false
	}
	thetaStart := math.Atan2(dA.Y, dA.X)
	thetaEnd := math.Atan2(dC.Y, dC.X)
	for thetaEnd < thetaStart {
		thetaEnd += 2 * math.Pi
	}
	dir := 1.0
	thetaRange := thetaEnd - thetaStart
	orthoAtoC := c.Sub(a)
	orthoAtoC = Vec2{orthoAtoC.Y, -orthoAtoC.X}
	if orthoAtoC.X*b.Sub(a).X+orthoAtoC.Y*b.Sub(a).Y < 0 {
		dir = -1.0
		thetaRange = 2*math.Pi - thetaRange
	}
	steps := int(math.Ceil(thetaRange * r / 4.0))
	if steps < 8 {
		steps = 8
	}
	if steps > 512 {
		steps = 512
	}
	out := make([]Vec2, 0, steps+1)
	for i := 0; i <= steps; i++ {
		frac := float64(i) / float64(steps)
		ang := thetaStart + dir*frac*thetaRange
		out = append(out, Vec2{center.X + math.Cos(ang)*r, center.Y + math.Sin(ang)*r})
	}
	return out, true
}

func approximateCatmull(pts []Vec2) []Vec2 {
	if len(pts) < 2 {
		return append([]Vec2(nil), pts...)
	}
	const detail = 24
	var out []Vec2
	for i := 0; i < len(pts)-1; i++ {
		v1 := pts[i]
		if i > 0 {
			v1 = pts[i-1]
		}
		v2 := pts[i]
		v3 := pts[i+1]
		v4 := v3
		if i+2 < len(pts) {
			v4 = pts[i+2]
		}
		for s := 0; s < detail; s++ {
			t := float64(s) / float64(detail)
			out = append(out, catmullPoint(v1, v2, v3, v4, t))
		}
	}
	out = append(out, pts[len(pts)-1])
	return out
}

func catmullPoint(v1, v2, v3, v4 Vec2, t float64) Vec2 {
	t2 := t * t
	t3 := t2 * t
	return Vec2{
		X: 0.5 * (2*v2.X + (-v1.X+v3.X)*t + (2*v1.X-5*v2.X+4*v3.X-v4.X)*t2 + (-v1.X+3*v2.X-3*v3.X+v4.X)*t3),
		Y: 0.5 * (2*v2.Y + (-v1.Y+v3.Y)*t + (2*v1.Y-5*v2.Y+4*v3.Y-v4.Y)*t2 + (-v1.Y+3*v2.Y-3*v3.Y+v4.Y)*t3),
	}
}
