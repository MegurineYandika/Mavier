package beatmap

import (
	"fmt"
	"os"
	"path/filepath"
	"testing"
)

func TestScrollIntegralAndCulling(t *testing.T) {
	dir := t.TempDir()
	osuPath := filepath.Join(dir, "test.osu")

	var sb string
	sb += "[General]\nMode: 3\nAudioFilename: audio.mp3\n\n"
	sb += "[Metadata]\nTitle: Test\nTitleUnicode: テスト曲\nArtist: Artist\nArtistUnicode: アーティスト\nCreator: Mapper\nVersion: 4K SV\n\n"
	sb += "[Difficulty]\nCircleSize: 4\nOverallDifficulty: 8\n\n"
	sb += "[TimingPoints]\n0,500,4,1,0,100,1,0\n1000,-50,4,1,0,100,0,0\n2000,-100,4,1,0,100,0,0\n\n"
	sb += "[HitObjects]\n"
	for i := 0; i < 16000; i++ {
		colX := 64 + (i%4)*128
		startT := i * 10
		if i%500 == 0 {
			sb += fmt.Sprintf("%d,192,%d,128,0,%d:0:0:0:0:\n", colX, startT, startT+2500)
		} else {
			sb += fmt.Sprintf("%d,192,%d,1,0,0:0:0:0:\n", colX, startT)
		}
	}
	if err := os.WriteFile(osuPath, []byte(sb), 0o644); err != nil {
		t.Fatal(err)
	}

	bm, err := ParseOsu(osuPath, 24.0)
	if err != nil {
		t.Fatalf("ParseOsu failed: %v", err)
	}
	if bm.KeyCount != 4 || len(bm.HitObjects) != 16000 {
		t.Fatalf("unexpected keycount=%d objects=%d", bm.KeyCount, len(bm.HitObjects))
	}
	if bm.DisplayTitle() != "テスト曲" || bm.DisplayArtist() != "アーティスト" {
		t.Fatalf("unicode metadata mismatch: %q / %q", bm.DisplayTitle(), bm.DisplayArtist())
	}

	// Verify 2.0x SV segment [1000, 2000) scrolls twice as fast as [0, 1000)
	d0 := bm.ScrollAt(1000) - bm.ScrollAt(0)
	d1 := bm.ScrollAt(2000) - bm.ScrollAt(1000)
	if d1 < d0*1.99 || d1 > d0*2.01 {
		t.Fatalf("expected 2x SV scroll distance: d0=%.4f d1=%.4f", d0, d1)
	}

	// Verify O(log N) culling returns bounded slice and preserves active long LN
	cur := bm.ScrollAt(1500)
	lo, hi := bm.VisibleScrollRange(cur-100, cur+400)
	if lo >= hi || hi-lo > 1000 {
		t.Fatalf("unexpected visible range lo=%d hi=%d", lo, hi)
	}
	// Long note at index 0 (0..2500ms) must still be included when cur is at 1500ms
	if lo != 0 {
		t.Fatalf("expected long note index 0 to remain visible at t=1500ms, got lo=%d", lo)
	}
}
