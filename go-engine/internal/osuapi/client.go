package osuapi

import (
	"bytes"
	"encoding/json"
	"fmt"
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
	"strconv"
	"strings"
	"sync"
	"time"

	_ "golang.org/x/image/webp"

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

type PlayerProfile struct {
	UserID      int64
	Username    string
	AvatarURL   string
	CountryCode string
	CountryName string
	GlobalRank  int
	CountryRank int
	ProfilePP   float64
	Avatar      image.Image
	Flag        image.Image
	FromAPI     bool
}

var (
	tokMu       sync.Mutex
	cachedCID   string
	cachedToken string
	cachedExp   time.Time
)

func loadEnvCredentials(envRoot string) (string, string) {
	candidates := []string{}
	addSearch := func(base string) {
		if base == "" {
			return
		}
		candidates = append(candidates,
			filepath.Join(base, ".env"),
			filepath.Join(base, "..", ".env"),
			filepath.Join(base, "..", "..", ".env"),
		)
	}
	addSearch(envRoot)
	if exe, err := os.Executable(); err == nil {
		addSearch(filepath.Dir(exe))
	}
	if wd, err := os.Getwd(); err == nil {
		addSearch(wd)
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
			if os.Getenv(k) == "" && v != "" {
				_ = os.Setenv(k, v)
			}
		}
		if os.Getenv("OSU_CLIENT_ID") != "" && os.Getenv("OSU_CLIENT_SECRET") != "" {
			break
		}
	}
	return strings.TrimSpace(os.Getenv("OSU_CLIENT_ID")), strings.TrimSpace(os.Getenv("OSU_CLIENT_SECRET"))
}

func getOAuthToken(client *http.Client, envRoot string) string {
	cid, csec := loadEnvCredentials(envRoot)
	if cid == "" || csec == "" || cid == "your_client_id_here" {
		return ""
	}
	tokMu.Lock()
	defer tokMu.Unlock()
	if cachedToken != "" && cachedCID == cid && time.Now().Before(cachedExp) {
		return cachedToken
	}
	form := url.Values{
		"client_id":     {cid},
		"client_secret": {csec},
		"grant_type":    {"client_credentials"},
		"scope":         {"public"},
	}
	tokResp, err := client.PostForm("https://osu.ppy.sh/oauth/token", form)
	if err != nil {
		return ""
	}
	defer tokResp.Body.Close()
	if tokResp.StatusCode != http.StatusOK {
		return ""
	}
	var tok struct {
		AccessToken string `json:"access_token"`
		ExpiresIn   int    `json:"expires_in"`
	}
	if json.NewDecoder(tokResp.Body).Decode(&tok) != nil || tok.AccessToken == "" {
		return ""
	}
	exp := tok.ExpiresIn
	if exp < 120 {
		exp = 3600
	}
	cachedCID = cid
	cachedToken = tok.AccessToken
	cachedExp = time.Now().Add(time.Duration(exp-60) * time.Second)
	return cachedToken
}

func difficultyModAcronyms(mods replay.Mods) []string {
	var out []string
	if mods&(replay.ModDoubleTime|replay.ModNightcore) != 0 {
		out = append(out, "DT")
	} else if mods&(replay.ModHalfTime|replay.ModDaycore) != 0 {
		out = append(out, "HT")
	}
	if mods&replay.ModEasy != 0 {
		out = append(out, "EZ")
	} else if mods&replay.ModHardRock != 0 {
		out = append(out, "HR")
	}
	return out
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
		client := &http.Client{Timeout: 8 * time.Second}
		if token := getOAuthToken(client, envRoot); token != "" {
			req, _ := http.NewRequest("GET", "https://osu.ppy.sh/api/v2/beatmaps/lookup?checksum="+url.QueryEscape(md5Lookup), nil)
			req.Header.Set("Authorization", "Bearer "+token)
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

						diffMods := difficultyModAcronyms(rep.Mods)
						effMode := int(rep.Mode)
						if effMode < 0 || effMode > 3 {
							effMode = bm.Mode
						}
						if data.ID > 0 && len(diffMods) > 0 {
							payload, _ := json.Marshal(map[string]any{
								"mods":    diffMods,
								"ruleset": replay.RulesetSlug(effMode),
							})
							areq, _ := http.NewRequest("POST", "https://osu.ppy.sh/api/v2/beatmaps/"+strconv.FormatInt(data.ID, 10)+"/attributes", bytes.NewReader(payload))
							areq.Header.Set("Authorization", "Bearer "+token)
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
										meta.StarRating = math.Round(ad.Attributes.StarRating*100.0) / 100.0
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
								meta.StarRating = math.Round(data.DifficultyRating*100) / 100
							}
							starSet = true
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

func downloadImage(client *http.Client, rawURL string) image.Image {
	if rawURL == "" {
		return nil
	}
	req, err := http.NewRequest("GET", rawURL, nil)
	if err != nil {
		return nil
	}
	req.Header.Set("User-Agent", "Mavier-Renderer/1.0")
	resp, err := client.Do(req)
	if err != nil {
		return nil
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return nil
	}
	img, _, err := image.Decode(resp.Body)
	if err != nil {
		return nil
	}
	return img
}

func FetchPlayerProfile(username string, offline bool, envRoot string) PlayerProfile {
	return FetchPlayerProfileForMode(username, 3, offline, envRoot)
}

func FetchPlayerProfileForMode(username string, mode int, offline bool, envRoot string) PlayerProfile {
	prof := PlayerProfile{Username: strings.TrimSpace(username)}
	if offline || prof.Username == "" {
		return prof
	}
	client := &http.Client{Timeout: 8 * time.Second}
	token := getOAuthToken(client, envRoot)
	if token == "" {
		return prof
	}

	apiURL := "https://osu.ppy.sh/api/v2/users/" + url.PathEscape(prof.Username) + "/" + replay.RulesetSlug(mode) + "?key=username"
	req, err := http.NewRequest("GET", apiURL, nil)
	if err != nil {
		return prof
	}
	req.Header.Set("Authorization", "Bearer "+token)
	resp, err := client.Do(req)
	if err != nil {
		return prof
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return prof
	}
	var udata struct {
		ID          int64  `json:"id"`
		Username    string `json:"username"`
		AvatarURL   string `json:"avatar_url"`
		CountryCode string `json:"country_code"`
		Country     struct {
			Code string `json:"code"`
			Name string `json:"name"`
		} `json:"country"`
		Statistics struct {
			GlobalRank  *int    `json:"global_rank"`
			CountryRank *int    `json:"country_rank"`
			PP          float64 `json:"pp"`
		} `json:"statistics"`
	}
	if json.NewDecoder(resp.Body).Decode(&udata) != nil {
		return prof
	}

	prof.FromAPI = true
	prof.UserID = udata.ID
	if udata.Username != "" {
		prof.Username = udata.Username
	}
	prof.AvatarURL = udata.AvatarURL
	if strings.HasPrefix(prof.AvatarURL, "/") {
		prof.AvatarURL = "https://osu.ppy.sh" + prof.AvatarURL
	}
	cc := strings.ToUpper(strings.TrimSpace(udata.CountryCode))
	if cc == "" {
		cc = strings.ToUpper(strings.TrimSpace(udata.Country.Code))
	}
	prof.CountryCode = cc
	prof.CountryName = strings.TrimSpace(udata.Country.Name)
	if udata.Statistics.GlobalRank != nil {
		prof.GlobalRank = *udata.Statistics.GlobalRank
	}
	if udata.Statistics.CountryRank != nil {
		prof.CountryRank = *udata.Statistics.CountryRank
	}
	prof.ProfilePP = udata.Statistics.PP

	if prof.AvatarURL != "" {
		prof.Avatar = downloadImage(client, prof.AvatarURL)
	}
	if len(prof.CountryCode) == 2 {
		prof.Flag = downloadImage(client, "https://flagcdn.com/w80/"+strings.ToLower(prof.CountryCode)+".png")
		if prof.Flag == nil {
			prof.Flag = downloadImage(client, "https://osu.ppy.sh/images/flags/"+prof.CountryCode+".png")
		}
	}
	return prof
}

func FetchPlayerAvatar(username string, offline bool, envRoot string) image.Image {
	return FetchPlayerProfile(username, offline, envRoot).Avatar
}

func FormatWithCommas(n int) string {
	s := strconv.Itoa(n)
	if len(s) <= 3 {
		return s
	}
	var out []byte
	rem := len(s) % 3
	if rem > 0 {
		out = append(out, s[:rem]...)
	}
	for i := rem; i < len(s); i += 3 {
		if len(out) > 0 {
			out = append(out, ',')
		}
		out = append(out, s[i:i+3]...)
	}
	return string(out)
}

func FormatProfileSubline(p PlayerProfile) string {
	var parts []string
	if p.GlobalRank > 0 {
		parts = append(parts, "#"+FormatWithCommas(p.GlobalRank)+" Global")
	}
	if p.CountryCode != "" && p.CountryRank > 0 {
		parts = append(parts, fmt.Sprintf("%s #%s", p.CountryCode, FormatWithCommas(p.CountryRank)))
	} else if p.CountryCode != "" {
		parts = append(parts, p.CountryCode)
	}
	return strings.Join(parts, "  \u2022  ")
}
