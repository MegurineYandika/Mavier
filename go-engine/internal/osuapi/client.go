package osuapi

import (
	"bytes"
	"encoding/json"
	"image"
	_ "image/gif"
	_ "image/jpeg"
	_ "image/png"
	"io"
	"math"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"time"

	"mavier/go-engine/internal/beatmap"
	"mavier/go-engine/internal/difficulty"
	"mavier/go-engine/internal/replay"
)

type ResolvedMetadata struct {
	TitleUnicode  string
	ArtistUnicode string
	Creator       string
	Version       string
	StarRating    float64
	PPAchieved    float64
	ModBadges     []string
	FromAPI       bool
}

func loadEnvCredentials(envRoot string) (string, string) {
	candidates := []string{}
	if envRoot != "" {
		candidates = append(candidates, filepath.Join(envRoot, ".env"))
	}
	if wd, err := os.Getwd(); err == nil {
		candidates = append(candidates, filepath.Join(wd, ".env"), filepath.Join(wd, "..", ".env"))
	}
	for _, p := range candidates {
		b, err := os.ReadFile(p)
		if err != nil {
			continue
		}
		for _, raw := range strings.Split(string(b), "\n") {
			line := strings.TrimSpace(raw)
			if line == "" || strings.HasPrefix(line, "#") {
				continue
			}
			idx := strings.IndexByte(line, '=')
			if idx < 0 {
				continue
			}
			k := strings.TrimSpace(line[:idx])
			v := strings.Trim(strings.TrimSpace(line[idx+1:]), `"'`)
			if os.Getenv(k) == "" {
				_ = os.Setenv(k, v)
			}
		}
		break
	}
	return strings.TrimSpace(os.Getenv("OSU_CLIENT_ID")), strings.TrimSpace(os.Getenv("OSU_CLIENT_SECRET"))
}

func EstimateManiaStarRating(bm *beatmap.Beatmap, rate float64) float64 {
	return difficulty.ComputeTimedDifficulty(bm, rate, 0.0, 32).FinalSR
}

func CalculateManiaPP(starRating float64, rep *replay.Replay, mods replay.Mods) float64 {
	pp := difficulty.CalculateManiaPPFromCounts(
		starRating,
		int(rep.CountGeki),
		int(rep.Count300),
		int(rep.CountKatu),
		int(rep.Count100),
		int(rep.Count50),
		int(rep.CountMiss),
		mods,
	)
	return math.Round(pp*100.0) / 100.0
}

func ResolveMetadataAndPP(bm *beatmap.Beatmap, rep *replay.Replay, offline bool, envRoot string) ResolvedMetadata {
	md5Lookup := rep.BeatmapMD5
	if md5Lookup == "" {
		md5Lookup = bm.MD5Hash
	}
	rate := rep.Mods.RateMultiplier()

	meta := ResolvedMetadata{
		TitleUnicode:  bm.DisplayTitle(),
		ArtistUnicode: bm.DisplayArtist(),
		Creator:       bm.Creator,
		Version:       bm.Version,
		ModBadges:     rep.Mods.Badges(),
	}
	if meta.Creator == "" {
		meta.Creator = "Unknown"
	}
	if meta.Version == "" {
		meta.Version = "Normal"
	}

	starSet := false
	if !offline && md5Lookup != "" {
		cid, csec := loadEnvCredentials(envRoot)
		if cid != "" && csec != "" && cid != "your_client_id_here" {
			client := &http.Client{Timeout: 6 * time.Second}
			form := url.Values{
				"client_id":     {cid},
				"client_secret": {csec},
				"grant_type":    {"client_credentials"},
				"scope":         {"public"},
			}
			if tokResp, err := client.PostForm("https://osu.ppy.sh/oauth/token", form); err == nil {
				defer tokResp.Body.Close()
				if tokResp.StatusCode == http.StatusOK {
					var tok struct {
						AccessToken string `json:"access_token"`
					}
					if json.NewDecoder(tokResp.Body).Decode(&tok) == nil && tok.AccessToken != "" {
						req, _ := http.NewRequest("GET", "https://osu.ppy.sh/api/v2/beatmaps/lookup?checksum="+url.QueryEscape(md5Lookup), nil)
						req.Header.Set("Authorization", "Bearer "+tok.AccessToken)
						if bmResp, err := client.Do(req); err == nil {
							defer bmResp.Body.Close()
							if bmResp.StatusCode == http.StatusOK {
								body, _ := io.ReadAll(bmResp.Body)
								var data struct {
									ID               int64   `json:"id"`
									Version          string  `json:"version"`
									DifficultyRating float64 `json:"difficulty_rating"`
									Beatmapset       struct {
										Title         string `json:"title"`
										TitleUnicode  string `json:"title_unicode"`
										Artist        string `json:"artist"`
										ArtistUnicode string `json:"artist_unicode"`
										Creator       string `json:"creator"`
									} `json:"beatmapset"`
								}
								if json.Unmarshal(body, &data) == nil {
									if data.Beatmapset.TitleUnicode != "" {
										meta.TitleUnicode = data.Beatmapset.TitleUnicode
									} else if data.Beatmapset.Title != "" {
										meta.TitleUnicode = data.Beatmapset.Title
									}
									if data.Beatmapset.ArtistUnicode != "" {
										meta.ArtistUnicode = data.Beatmapset.ArtistUnicode
									} else if data.Beatmapset.Artist != "" {
										meta.ArtistUnicode = data.Beatmapset.Artist
									}
									if data.Beatmapset.Creator != "" {
										meta.Creator = data.Beatmapset.Creator
									}
									if data.Version != "" {
										meta.Version = data.Version
									}
									meta.FromAPI = true

									if data.ID > 0 && (rep.ModsRaw&uint32(replay.ModDoubleTime|replay.ModNightcore|replay.ModHalfTime|replay.ModEasy|replay.ModHardRock)) != 0 {
										payload, _ := json.Marshal(map[string]any{
											"mods":    rep.ModsRaw,
											"ruleset": "mania",
										})
										areq, _ := http.NewRequest("POST", "https://osu.ppy.sh/api/v2/beatmaps/"+strconvFormatInt(data.ID)+"/attributes", bytes.NewReader(payload))
										areq.Header.Set("Authorization", "Bearer "+tok.AccessToken)
										areq.Header.Set("Content-Type", "application/json")
										if aresp, err := client.Do(areq); err == nil {
											defer aresp.Body.Close()
											if aresp.StatusCode == http.StatusOK {
												var ad struct {
													Attributes struct {
														StarRating float64 `json:"star_rating"`
													} `json:"attributes"`
												}
												if json.NewDecoder(aresp.Body).Decode(&ad) == nil && ad.Attributes.StarRating > 0 {
													meta.StarRating = ad.Attributes.StarRating
													starSet = true
												}
											}
										}
									}

									if !starSet && data.DifficultyRating > 0 {
										if rate > 1.0 {
											meta.StarRating = math.Round(data.DifficultyRating*math.Pow(rate, 0.72)*100) / 100
										} else if rate < 1.0 {
											meta.StarRating = math.Round(data.DifficultyRating*math.Pow(rate, 0.85)*100) / 100
										} else {
											meta.StarRating = data.DifficultyRating
										}
										starSet = true
									}
								}
							}
						}
					}
				}
			}
		}
	}

	ppSet := false
	if !starSet {
		scTD, scPP, usedSC := difficulty.ComputeTimedDifficultyWithSC(
			bm,
			rep.Mods,
			int(rep.CountGeki),
			int(rep.Count300),
			int(rep.CountKatu),
			int(rep.Count100),
			int(rep.Count50),
			int(rep.CountMiss),
			int(rep.TotalScore),
			32,
			0.0,
			envRoot,
		)
		meta.StarRating = scTD.FinalSR
		if usedSC && scPP >= 0 {
			meta.PPAchieved = scPP
			ppSet = true
		}
	}
	if !ppSet {
		meta.PPAchieved = CalculateManiaPP(meta.StarRating, rep, rep.Mods)
	}
	return meta
}

func FetchPlayerAvatar(username string, offline bool, envRoot string) image.Image {
	if offline || strings.TrimSpace(username) == "" {
		return nil
	}
	cid, csec := loadEnvCredentials(envRoot)
	if cid == "" || csec == "" || cid == "your_client_id_here" {
		return nil
	}
	client := &http.Client{Timeout: 6 * time.Second}
	form := url.Values{
		"client_id":     {cid},
		"client_secret": {csec},
		"grant_type":    {"client_credentials"},
		"scope":         {"public"},
	}
	tokResp, err := client.PostForm("https://osu.ppy.sh/oauth/token", form)
	if err != nil {
		return nil
	}
	defer tokResp.Body.Close()
	if tokResp.StatusCode != http.StatusOK {
		return nil
	}
	var tok struct {
		AccessToken string `json:"access_token"`
	}
	if json.NewDecoder(tokResp.Body).Decode(&tok) != nil || tok.AccessToken == "" {
		return nil
	}
	apiURL := "https://osu.ppy.sh/api/v2/users/" + url.PathEscape(strings.TrimSpace(username)) + "/mania?key=username"
	req, err := http.NewRequest("GET", apiURL, nil)
	if err != nil {
		return nil
	}
	req.Header.Set("Authorization", "Bearer "+tok.AccessToken)
	resp, err := client.Do(req)
	if err != nil {
		return nil
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return nil
	}
	var udata struct {
		AvatarURL string `json:"avatar_url"`
	}
	if json.NewDecoder(resp.Body).Decode(&udata) != nil || udata.AvatarURL == "" {
		return nil
	}
	avURL := udata.AvatarURL
	if strings.HasPrefix(avURL, "/") {
		avURL = "https://osu.ppy.sh" + avURL
	}
	avResp, err := client.Get(avURL)
	if err != nil {
		return nil
	}
	defer avResp.Body.Close()
	if avResp.StatusCode != http.StatusOK {
		return nil
	}
	img, _, err := image.Decode(avResp.Body)
	if err != nil {
		return nil
	}
	return img
}

func strconvFormatInt(v int64) string {
	if v == 0 {
		return "0"
	}
	var buf [20]byte
	i := len(buf)
	neg := v < 0
	if neg {
		v = -v
	}
	for v > 0 {
		i--
		buf[i] = byte('0' + v%10)
		v /= 10
	}
	if neg {
		i--
		buf[i] = '-'
	}
	return string(buf[i:])
}
