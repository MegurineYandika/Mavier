using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.Loader;
using System.Text.Json;
using System.Threading;
using PpCalculator;

namespace ScPpBridge;

internal static class Program
{
    private static string _scDir = "";

    public static int Main(string[] args)
    {
        CultureInfo.DefaultThreadCurrentCulture = CultureInfo.InvariantCulture;
        CultureInfo.DefaultThreadCurrentUICulture = CultureInfo.InvariantCulture;

        // Locate StreamCompanion runtime directory
        var baseDir = AppContext.BaseDirectory;
        var candidates = new[]
        {
            Path.GetFullPath(Path.Combine(baseDir, "..", "..", "..", "External Runtime, Browser", "StreamCompanion")),
            Path.GetFullPath(Path.Combine(Directory.GetCurrentDirectory(), "External Runtime, Browser", "StreamCompanion")),
            @"D:\Mavier\External Runtime, Browser\StreamCompanion",
        };
        _scDir = candidates.FirstOrDefault(Directory.Exists) ?? candidates[0];

        AssemblyLoadContext.Default.Resolving += ResolveScAssembly;

        return Run(args);
    }

    private static Assembly? ResolveScAssembly(AssemblyLoadContext ctx, AssemblyName name)
    {
        if (string.IsNullOrEmpty(name.Name))
            return null;

        var direct = Path.Combine(_scDir, name.Name + ".dll");
        if (File.Exists(direct))
            return ctx.LoadFromAssemblyPath(direct);

        var pluginDll = Path.Combine(_scDir, "Plugins", "Dlls", name.Name + ".dll");
        if (File.Exists(pluginDll))
            return ctx.LoadFromAssemblyPath(pluginDll);

        return null;
    }

    private static int Run(string[] args)
    {
        string mapPath = "";
        string modsRaw = "";
        int bins = 64;
        int? geki = null, hit300 = null, katu = null, good100 = null, meh50 = null;
        int miss = 0;
        int score = 1000000;
        bool hasCounts = false;

        for (int i = 0; i < args.Length; i++)
        {
            string a = args[i];
            string next = (i + 1 < args.Length) ? args[i + 1] : "";
            switch (a)
            {
                case "--map": mapPath = next; i++; break;
                case "--mods": modsRaw = next; i++; break;
                case "--bins": int.TryParse(next, out bins); i++; break;
                case "--geki": if (int.TryParse(next, out var g)) { geki = g; hasCounts = true; } i++; break;
                case "--300": if (int.TryParse(next, out var h3)) { hit300 = h3; hasCounts = true; } i++; break;
                case "--katu": if (int.TryParse(next, out var k)) { katu = k; hasCounts = true; } i++; break;
                case "--100": if (int.TryParse(next, out var h1)) { good100 = h1; hasCounts = true; } i++; break;
                case "--50": if (int.TryParse(next, out var h5)) { meh50 = h5; hasCounts = true; } i++; break;
                case "--miss": if (int.TryParse(next, out var m)) { miss = m; hasCounts = true; } i++; break;
                case "--score": if (int.TryParse(next, out var sc)) { score = sc; } i++; break;
            }
        }

        if (string.IsNullOrWhiteSpace(mapPath) || !File.Exists(mapPath))
        {
            Console.WriteLine(JsonSerializer.Serialize(new { ok = false, error = "Map file not found" }));
            return 1;
        }
        if (bins < 8) bins = 64;

        try
        {
            var calc = new ManiaCalculator();
            calc.PreProcess(mapPath);

            var modList = modsRaw
                .Split(new[] { ',', ' ', '+' }, StringSplitOptions.RemoveEmptyEntries)
                .Select(m => m.Trim().ToUpperInvariant())
                .Where(m => m != "NM" && m != "NONE")
                .Distinct()
                .ToArray();

            calc.Mods = modList;
            calc.Score = score;
            calc.UseScoreMultiplier = false;
            if (hasCounts)
            {
                calc.Gekis = geki ?? 0;
                calc.Hit300 = hit300 ?? 0;
                calc.Katus = katu ?? 0;
                calc.Goods = good100 ?? 0;
                calc.Mehs = meh50 ?? 0;
                calc.Misses = miss;
            }
            else
            {
                calc.Accuracy = 100.0;
                calc.Misses = 0;
            }

            var perf = calc.Calculate(CancellationToken.None);
            double finalPp = (perf != null && perf.Total >= 0 && !double.IsNaN(perf.Total) && !double.IsInfinity(perf.Total))
                ? Math.Round(perf.Total, 2)
                : 0.0;

            var hitObjects = calc.PlayableBeatmap.HitObjects;
            double startMs = hitObjects.Count > 0 ? hitObjects[0].StartTime : 0.0;
            double endMs = hitObjects.Count > 0 ? Math.Max(startMs + 1.0, calc.BeatmapLength) : 1000.0;

            // Sample StreamCompanion's official TimedDifficultyAttributes cleanly across the map
            int sampleCount = Math.Clamp(hitObjects.Count > 0 ? (int)Math.Ceiling((endMs - startMs) / 400.0) : 64, 32, 600);
            var timesMs = new List<double>(sampleCount + 1);
            var timedSr = new List<double>(sampleCount + 1);
            double finalSr = 0.0;

            for (int i = 0; i <= sampleCount; i++)
            {
                double t = startMs + ((endMs - startMs) * i) / sampleCount;
                var da = calc.DifficultyAttributesAt(t);
                double sr = (da != null && !double.IsNaN(da.StarRating) && !double.IsInfinity(da.StarRating))
                    ? da.StarRating
                    : finalSr;
                timesMs.Add(Math.Round(t, 1));
                timedSr.Add(Math.Round(sr, 4));
                if (sr > 0) finalSr = sr;
            }
            var lastDa = calc.DifficultyAttributesAt(endMs + 60000.0);
            if (lastDa != null && lastDa.StarRating > 0 && !double.IsNaN(lastDa.StarRating))
            {
                finalSr = lastDa.StarRating;
            }

            // StreamCompanion official Strain Graph bins
            var strainDict = calc.GetStrainValues(bins);
            var rawBins = new List<double>(bins);
            if (strainDict != null && strainDict.Count > 0)
            {
                foreach (var kv in strainDict.OrderBy(k => k.Key))
                {
                    double v = double.IsNaN(kv.Value) || double.IsInfinity(kv.Value) ? 0.0 : kv.Value;
                    rawBins.Add(v);
                }
            }
            double maxStrain = rawBins.Count > 0 ? rawBins.Max() : 1.0;
            if (maxStrain <= 1e-6) maxStrain = 1.0;
            var graphBins = rawBins.Select(v => Math.Round(Math.Clamp(v / maxStrain, 0.04, 1.0), 4)).ToList();

            var payload = new
            {
                ok = true,
                source = "StreamCompanion",
                final_sr = Math.Round(finalSr, 2),
                final_pp = finalPp,
                start_time_ms = Math.Round(startMs, 1),
                end_time_ms = Math.Round(endMs, 1),
                times_ms = timesMs,
                timed_sr = timedSr,
                graph_bins = graphBins,
            };
            Console.WriteLine(JsonSerializer.Serialize(payload));
            return 0;
        }
        catch (Exception ex)
        {
            Console.WriteLine(JsonSerializer.Serialize(new { ok = false, error = ex.Message }));
            return 1;
        }
    }
}
