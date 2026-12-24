package catch

// LegacyRandom matches osu!framework / osu!lazer LegacyRandom (xorshift128) with seed 1337.
type LegacyRandom struct {
	x, y, z, w uint32
}

const (
	legacyY       uint32  = 842502087
	legacyZ       uint32  = 3579807591
	legacyW       uint32  = 273326509
	realUnitInt   float64 = 1.0 / 2147483648.0 // 1.0 / (Int32.MaxValue + 1.0)
	legacyIntMask uint32  = 0x7FFFFFFF
)

func NewLegacyRandom(seed int) *LegacyRandom {
	return &LegacyRandom{
		x: uint32(seed),
		y: legacyY,
		z: legacyZ,
		w: legacyW,
	}
}

func (r *LegacyRandom) NextUInt() uint32 {
	t := r.x ^ (r.x << 11)
	r.x = r.y
	r.y = r.z
	r.z = r.w
	r.w = r.w ^ (r.w >> 19) ^ t ^ (t >> 8)
	return r.w
}

func (r *LegacyRandom) Next() int {
	return int(r.NextUInt() & legacyIntMask)
}

func (r *LegacyRandom) NextDouble() float64 {
	return realUnitInt * float64(r.Next())
}

func (r *LegacyRandom) NextRange(lower, upper int) int {
	if lower >= upper {
		return lower
	}
	return lower + int(r.NextDouble()*float64(upper-lower))
}
