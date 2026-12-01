// GameConfig.cs
// Every tunable number from section 13 of the design doc, in one asset.
// Create it with: Assets > Create > Lookout > Game Config
// All game systems read from this. Change numbers here while playtesting,
// never inside the other scripts.
//
// Conventions:
//  - Strength is 1 to 5. Arrays indexed by strength use index (strength - 1).
//  - "p" is shift progress from 0 (start) to 1 (end). Values that change over
//    the shift are linearly interpolated between their start and end value.
//  - Wind is -1 to 1 here (the packet carries -100 to 100, ControllerLink converts).

using System;
using UnityEngine;

[Serializable]
public struct FloatRange
{
    public float min;
    public float max;

    public FloatRange(float min, float max)
    {
        this.min = min;
        this.max = max;
    }

    public float Random() => UnityEngine.Random.Range(min, max);

    public static FloatRange Lerp(FloatRange a, FloatRange b, float t) => new FloatRange(Mathf.Lerp(a.min, b.min, t), Mathf.Lerp(a.max, b.max, t));
}

[Serializable]
public struct CrewDef
{
    public string name;
    [Tooltip("Strongest fire this crew puts out. A crew also beats anything weaker.")]
    public int maxStrength;
    [Tooltip("Seconds from tap until the crew arrives.")]
    public float travelTime;
    [Tooltip("Seconds before this card can be used again (starts at the tap).")]
    public float cooldown;
}

[CreateAssetMenu(fileName = "GameConfig", menuName = "Lookout/Game Config")]
public class GameConfig : ScriptableObject
{
    public const int StrengthLevels = 5;
    public const int CrewTypes = 3;

    [Header("Shift")]
    [Tooltip("Seconds. 300 = 5 minutes.")]
    public float shiftLength = 300f;
    [Tooltip("Seconds after start when the first fire appears.")]
    public FloatRange firstFireDelay = new FloatRange(5f, 8f);
    public float startingMeter = 100f;

    [Header("New fires (T1, seconds between fires)")]
    public FloatRange t1Start = new FloatRange(25f, 35f);
    public FloatRange t1End = new FloatRange(8f, 12f);
    [Tooltip("No new random fire starts while this many sectors are burning. Spread still happens.")]
    public int maxFiresForNewSpawn = 3;

    [Header("Wind (T3, seconds between wind shifts)")]
    public FloatRange t3Start = new FloatRange(40f, 60f);
    public FloatRange t3End = new FloatRange(20f, 30f);
    [Tooltip("|wind| below this counts as calm. Wind is -1..1, so 0.15 = 15 of 100.")]
    public float calmThreshold = 0.15f;

    [Header("Fire strength PMF (weights for strength 1..5, normalised at runtime)")]
    public float[] strengthWeightsStart = { 45f, 30f, 15f, 8f, 2f };
    public float[] strengthWeightsEnd = { 10f, 20f, 30f, 25f, 15f };

    [Header("Per strength 1..5")]
    [Tooltip("T2: seconds before an unattended fire spreads, in calm wind.")]
    public FloatRange[] spreadDelayCalm =
    {
        new FloatRange(30f, 40f),
        new FloatRange(25f, 35f),
        new FloatRange(20f, 30f),
        new FloatRange(15f, 25f),
        new FloatRange(12f, 18f)
    };
    [Tooltip("Forest meter drain per second, per burning fire.")]
    public float[] drainPerSecond = { 0.15f, 0.25f, 0.40f, 0.60f, 0.90f };

    [Header("Wind effect on spread")]
    [Tooltip("T2 is multiplied by (1 - this * |wind|). 0.5 = full wind makes spread 50% faster.")]
    public float windSpreadFactor = 0.5f;

    [Header("Crews (Ground, Helicopter, Air tanker)")]
    public CrewDef[] crews =
    {
        new CrewDef { name = "Ground crew", maxStrength = 2, travelTime = 4f, cooldown = 6f },
        new CrewDef { name = "Helicopter",  maxStrength = 4, travelTime = 3f, cooldown = 12f },
        new CrewDef { name = "Air tanker",  maxStrength = 5, travelTime = 3f, cooldown = 20f }
    };

    [Header("Alarm")]
    [Tooltip("Alarm is on while total drain per second is at or above this.")]
    public float alarmThreshold = 1.2f;

    [Header("Radio (units of the 0..1000 calibrated range)")]
    public int sectorCount = 10;
    public float radioRange = 1000f;
    [Tooltip("Tuned when within this distance of a channel centre.")]
    public float tunedWindow = 20f;
    [Tooltip("Static01 = min(1, distance from centre / this).")]
    public float staticFalloff = 50f;
    public float frequencyMin = 150f;
    public float frequencyMax = 160f;

    [Header("Shared variables with Ahmadd")]
    public float zoomMax = 2.5f;
    [Tooltip("Seconds without a valid packet before the link counts as disconnected.")]
    public float heartbeatTimeout = 0.5f;



    //Helpers

    //Shift progress 0..1 from elapsed seconds.
    public float Progress01(float elapsedSeconds) =>
        shiftLength <= 0f ? 1f : Mathf.Clamp01(elapsedSeconds / shiftLength);

    //Seconds until the next new fire (T1), given shift progress p.
    public float RollFireInterval(float p) => FloatRange.Lerp(t1Start, t1End, p).Random();

    //Seconds until the next wind shift (T3), given shift progress p.
    public float RollWindInterval(float p) => FloatRange.Lerp(t3Start, t3End, p).Random();

    //Draws a fire strength 1..5 from the PMF at progress p.
    public int RollStrength(float p)
    {
        float total = 0f;
        float[] w = new float[StrengthLevels];
        for (int i = 0; i < StrengthLevels; i++)
        {
            w[i] = Mathf.Max(0f, Mathf.Lerp(strengthWeightsStart[i], strengthWeightsEnd[i], p));
            total += w[i];
        }
        if (total <= 0f) return 1;

        float roll = UnityEngine.Random.value * total;
        for (int i = 0; i < StrengthLevels; i++)
        {
            roll -= w[i];
            if (roll <= 0f) return i + 1;
        }
        return StrengthLevels;
    }

    //Seconds until a fire of this strength spreads (T2), shortened by |wind| (0..1).
    public float RollSpreadDelay(int strength, float windAbs01)
    {
        int i = Mathf.Clamp(strength, 1, StrengthLevels) - 1;
        float factor = 1f - windSpreadFactor * Mathf.Clamp01(windAbs01);
        return spreadDelayCalm[i].Random() * factor;
    }

    public float DrainFor(int strength)
    {
        if (strength < 1) return 0f;
        return drainPerSecond[Mathf.Min(strength, StrengthLevels) - 1];
    }

    //False for None and Unknown, which never dispatch a crew.
    public bool TryGetCrew(CardType card, out CrewDef crew)
    {
        int i = (int)card - 1;
        if (i < 0 || i >= crews.Length)
        {
            crew = default;
            return false;
        }
        crew = crews[i];
        return true;
    }

    //Keeps arrays the right length if someone edits them in the Inspector.
    private void OnValidate()
    {
        Array.Resize(ref strengthWeightsStart, StrengthLevels);
        Array.Resize(ref strengthWeightsEnd, StrengthLevels);
        Array.Resize(ref spreadDelayCalm, StrengthLevels);
        Array.Resize(ref drainPerSecond, StrengthLevels);
        Array.Resize(ref crews, CrewTypes);
    }
}