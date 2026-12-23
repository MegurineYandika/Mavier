package difficulty

import (
	"encoding/json"
	"math"
	"os"
	"os/exec"
	"path/filepath"
	"sort"
	"strconv"
	"strings"

	"mavier/go-engine/internal/beatmap"
	"mavier/go-engine/internal/replay"
)

// TimedDifficulty mirrors StreamCompanion's TimedDifficultyAttributes & StrainGraph.
type TimedDifficulty struct {
	TimesMs        []float64
	TimedSR        []float64
	SectionStrains []float64
	GraphBins      []float64
	StartTimeMs    float64
	EndTimeMs      float64
	FinalSR        float64
}

func (td *TimedDifficulty) StarRatingAt(tMapMs float64) float64 {
	if td == nil || len(td.TimesMs) == 0 {
		if td != nil {
			return td.FinalSR
		}
		return 0.0
	}
	idx := sort.Search(len(td.TimesMs), func(i int) bool { return td.TimesMs[i] > tMapMs }) - 1
	if idx < 0 {
		return 0.0
	}
	if idx >= len(td.TimedSR) {
		return td.TimedSR[len(td.TimedSR)-1]
	}
	return td.TimedSR[idx]
}

func (td *TimedDifficulty) ProgressAt(tMapMs float64) float64 {
	if td == nil {
		return 0.0
	}
	span := math.Max(1.0, td.EndTimeMs-td.StartTimeMs)
	p := (tMapMs - td.StartTimeMs) / span
	if p < 0.0 {
		return 0.0
	}
	if p > 1.0 {
		return 1.0
	}
	return p
}

// CalculateManiaPPFromCounts computes live or final osu!mania PP using 320/300/200/100/50 weights.
func CalculateManiaPPFromCounts(starRating float64, c300g, c300, c200, c100, c50, cMiss int, mods replay.Mods) float64 {
	totalHits := c300g + c300 + c200 + c100 + c50 + cMiss
	if totalHits <= 0 || starRating <= 0.0 {
		return 0.0
	}
	weighted := 320.0*float64(c300g) +
		300.0*float64(c300) +
		200.0*float64(c200) +
		100.0*float64(c100) +
		50.0*float64(c50)
	customAcc := weighted / (320.0 * float64(totalHits))
	accFactor := math.Max(0.0, 5.0*customAcc-4.0)

	diffVal := 8.0 *
		math.Pow(math.Max(starRating-0.15, 0.05), 2.2) *
		accFactor *
		(1.0 + 0.1*math.Min(1.0, float64(totalHits)/1500.0))

	mult := 1.0
	if (mods & replay.ModNoFail) != 0 {
		mult *= math.Max(0.5, 1.0-0.02*float64(cMiss))
	}
	if (mods & replay.ModEasy) != 0 {
		mult *= 0.5
	}
	return math.Max(0.0, diffVal*mult)
}

// ComputeTimedDifficulty precomputes 400ms strain sections, cumulative Timed SR, and normalized Strain Graph.
func ComputeTimedDifficulty(bm *beatmap.Beatmap, rate float64, targetSR float64, graphBinCount int) *TimedDifficulty {
	if graphBinCount < 8 {
		graphBinCount = 100
	}
	objs := bm.HitObjects
	if len(objs) < 2 {
		sr := 0.5
		if targetSR > 0.0 {
			sr = targetSR
		}
		bins := make([]float64, graphBinCount)
		for i := range bins {
			bins[i] = 0.1
		}
		return &TimedDifficulty{
			TimesMs:        []float64{0.0},
			TimedSR:        []float64{sr},
			SectionStrains: []float64{0.0},
			GraphBins:      bins,
			StartTimeMs:    0.0,
			EndTimeMs:      1000.0,
			FinalSR:        math.Round(sr*100.0) / 100.0,
		}
	}

	if rate < 0.25 {
		rate = 0.25
	}
	kc := bm.KeyCount
	if kc < 1 {
		kc = 1
	}
	indStrain := make([]float64, kc)
	overallStrain := 1.0
	heldUntil := make([]float64, kc)
	for i := range heldUntil {
		heldUntil[i] = -1e9
	}

	const strainStep = 400.0
	firstT := objs[0].StartTime / rate
	curSecEnd := math.Ceil(firstT/strainStep) * strainStep
	maxStrain := 0.0

	var peaks []float64
	var secTimesMapMs []float64
	prevTime := firstT

	for _, obj := range objs {
		t := obj.StartTime / rate
		endT := obj.EndTime / rate
		for t > curSecEnd {
			peaks = append(peaks, maxStrain)
			secTimesMapMs = append(secTimesMapMs, curSecEnd*rate)
			dtSec := (curSecEnd - prevTime) / 1000.0
			if dtSec > 0.0 {
				decayInd := math.Pow(0.125, dtSec)
				bestInd := 0.0
				for k := 0; k < kc; k++ {
					indStrain[k] *= decayInd
					if indStrain[k] > bestInd {
						bestInd = indStrain[k]
					}
				}
				overallStrain *= math.Pow(0.30, dtSec)
				maxStrain = bestInd + overallStrain
			} else {
				maxStrain = 0.0
			}
			curSecEnd += strainStep
		}

		dt := math.Max(0.0, t-prevTime) / 1000.0
		col := obj.Column
		if col < 0 {
			col = 0
		} else if col >= kc {
			col = kc - 1
		}

		holdFactor := 1.0
		holdAddition := 0.0
		for k := 0; k < kc; k++ {
			if k != col && heldUntil[k] > t+1.0 {
				holdFactor = 1.25
				if heldUntil[k] > endT+1.0 {
					holdAddition = 0.35
				}
				break
			}
		}

		if dt > 0.001 {
			indStrain[col] = indStrain[col]*math.Pow(0.125, dt) + 2.0*holdFactor
			overallStrain = overallStrain*math.Pow(0.30, dt) + (1.0+holdAddition)*holdFactor
		} else {
			indStrain[col] += 0.5 * holdFactor
			overallStrain += 0.25 * (1.0 + holdAddition) * holdFactor
		}

		cur := indStrain[col] + overallStrain
		if cur > maxStrain {
			maxStrain = cur
		}
		if endT > heldUntil[col] {
			heldUntil[col] = endT
		}
		prevTime = t
	}

	peaks = append(peaks, maxStrain)
	secTimesMapMs = append(secTimesMapMs, objs[len(objs)-1].EndTime)

	// Cumulative Timed SR (StreamCompanion TimedDifficultyAttributes)
	sortedPeaks := make([]float64, 0, len(peaks))
	timedSR := make([]float64, 0, len(peaks))
	for _, p := range peaks {
		pos := sort.SearchFloat64s(sortedPeaks, p)
		sortedPeaks = append(sortedPeaks, 0)
		copy(sortedPeaks[pos+1:], sortedPeaks[pos:])
		sortedPeaks[pos] = p

		diff := 0.0
		w := 1.0
		startIdx := len(sortedPeaks) - 64
		if startIdx < 0 {
			startIdx = 0
		}
		for idx := len(sortedPeaks) - 1; idx >= startIdx; idx-- {
			diff += sortedPeaks[idx] * w
			w *= 0.9
		}
		timedSR = append(timedSR, math.Max(0.1, diff*0.018*0.55))
	}

	localFinalSR := 0.5
	if len(timedSR) > 0 {
		localFinalSR = timedSR[len(timedSR)-1]
	}
	finalSR := math.Round(localFinalSR*100.0) / 100.0
	if targetSR > 0.0 && localFinalSR > 0.0 {
		scale := targetSR / localFinalSR
		for i := range timedSR {
			timedSR[i] *= scale
		}
		finalSR = math.Round(targetSR*100.0) / 100.0
	}

	// Resample into normalized graph bins
	nSec := len(peaks)
	rawBins := make([]float64, graphBinCount)
	peakMax := 0.0
	for b := 0; b < graphBinCount; b++ {
		i0 := (b * nSec) / graphBinCount
		i1 := ((b + 1) * nSec) / graphBinCount
		if i1 <= i0 {
			i1 = i0 + 1
		}
		if i1 > nSec {
			i1 = nSec
		}
		mx := 0.0
		for i := i0; i < i1; i++ {
			if peaks[i] > mx {
				mx = peaks[i]
			}
		}
		rawBins[b] = mx
		if mx > peakMax {
			peakMax = mx
		}
	}
	if peakMax <= 1e-6 {
		peakMax = 1.0
	}
	graphBins := make([]float64, graphBinCount)
	for b, v := range rawBins {
		nv := v / peakMax
		if nv < 0.04 {
			nv = 0.04
		} else if nv > 1.0 {
			nv = 1.0
		}
		graphBins[b] = nv
	}

	endMs := bm.LastObjectTime
	if endMs <= objs[0].StartTime {
		endMs = objs[0].StartTime + 1.0
	}
	return &TimedDifficulty{
		TimesMs:        secTimesMapMs,
		TimedSR:        timedSR,
		SectionStrains: peaks,
		GraphBins:      graphBins,
		StartTimeMs:    objs[0].StartTime,
		EndTimeMs:      endMs,
		FinalSR:        finalSR,
	}
}

func findSCBridge(repoRoot string) string {
	candidates := []string{}
	if repoRoot != "" {
		candidates = append(candidates, filepath.Join(repoRoot, "tools", "sc-pp-bridge", "bin", "sc-pp-bridge.exe"))
	}
	if exe, err := os.Executable(); err == nil {
		exeDir := filepath.Dir(exe)
		candidates = append(candidates,
			filepath.Join(exeDir, "..", "tools", "sc-pp-bridge", "bin", "sc-pp-bridge.exe"),
			filepath.Join(exeDir, "tools", "sc-pp-bridge", "bin", "sc-pp-bridge.exe"),
		)
	}
	if wd, err := os.Getwd(); err == nil {
		candidates = append(candidates,
			filepath.Join(wd, "tools", "sc-pp-bridge", "bin", "sc-pp-bridge.exe"),
			filepath.Join(wd, "..", "tools", "sc-pp-bridge", "bin", "sc-pp-bridge.exe"),
		)
	}
	for _, c := range candidates {
		if st, err := os.Stat(c); err == nil && !st.IsDir() {
			return c
		}
	}
	return ""
}

type scBridgeResp struct {
	OK          bool      `json:"ok"`
	FinalSR     float64   `json:"final_sr"`
	FinalPP     float64   `json:"final_pp"`
	StartTimeMs float64   `json:"start_time_ms"`
	EndTimeMs   float64   `json:"end_time_ms"`
	TimesMs     []float64 `json:"times_ms"`
	TimedSR     []float64 `json:"timed_sr"`
	GraphBins   []float64 `json:"graph_bins"`
}

// ComputeTimedDifficultyWithSC invokes StreamCompanion's official PpCalculator.dll via sc-pp-bridge.exe,
// falling back seamlessly to the native Go strain calculator if unavailable.
func ComputeTimedDifficultyWithSC(
	bm *beatmap.Beatmap,
	mods replay.Mods,
	c300g, c300, c200, c100, c50, cMiss, score int,
	graphBinCount int,
	targetSR float64,
	repoRoot string,
) (*TimedDifficulty, float64, bool) {
	if graphBinCount < 8 {
		graphBinCount = 64
	}
	bridge := findSCBridge(repoRoot)
	if bridge != "" && bm != nil && bm.Path != "" {
		var filteredMods []string
		for _, m := range mods.Badges() {
			if m != "NM" {
				filteredMods = append(filteredMods, m)
			}
		}
		args := []string{
			"--map", bm.Path,
			"--mods", strings.Join(filteredMods, ","),
			"--bins", strconv.Itoa(graphBinCount),
		}
		if (c300g + c300 + c200 + c100 + c50 + cMiss) > 0 {
			args = append(args,
				"--geki", strconv.Itoa(c300g),
				"--300", strconv.Itoa(c300),
				"--katu", strconv.Itoa(c200),
				"--100", strconv.Itoa(c100),
				"--50", strconv.Itoa(c50),
				"--miss", strconv.Itoa(cMiss),
				"--score", strconv.Itoa(score),
			)
		}
		out, err := exec.Command(bridge, args...).Output()
		if err == nil {
			lines := strings.Split(strings.TrimSpace(string(out)), "\n")
			if len(lines) > 0 {
				var resp scBridgeResp
				if json.Unmarshal([]byte(lines[len(lines)-1]), &resp) == nil && resp.OK {
					td := &TimedDifficulty{
						TimesMs:     resp.TimesMs,
						TimedSR:     resp.TimedSR,
						GraphBins:   resp.GraphBins,
						StartTimeMs: resp.StartTimeMs,
						EndTimeMs:   resp.EndTimeMs,
						FinalSR:     math.Round(resp.FinalSR*100.0) / 100.0,
					}
					return td, math.Round(resp.FinalPP*100.0) / 100.0, true
				}
			}
		}
	}

	td := ComputeTimedDifficulty(bm, mods.RateMultiplier(), targetSR, graphBinCount)
	pp := math.Round(CalculateManiaPPFromCounts(td.FinalSR, c300g, c300, c200, c100, c50, cMiss, mods)*100.0) / 100.0
	return td, pp, false
}
