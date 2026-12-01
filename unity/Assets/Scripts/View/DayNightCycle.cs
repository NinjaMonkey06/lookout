// DayNightCycle.cs — Ahmad (design doc, section 14: "the shift starts at dusk and ends at dawn").
//
// Drives the lighting from the shift's progress p (0 = shift start, 1 = shift end):
//   p = 0      dusk: low orange sun in the west
//   p ~ 0.15   sunset: sun dips below the horizon
//   p = 0.5    deep night: sun far below, moonlight only
//   p ~ 0.85   first light in the east
//   p = 1      dawn: low warm sun in the east
//
// The sun travels from west, under the ground, to east. Unity's procedural skybox follows the sun
// light by itself (sunset colours, dark sky, sunrise). On top of that this script animates:
// sun colour + intensity, a dim moon light, ambient light, fog colour and skybox exposure.
//
// It reads GameManager's clock, so pausing freezes the sky and a restart resets it.
// Night stays readable on purpose: spotting smoke is the game.

using UnityEngine;
using UnityEngine.Rendering;

public class DayNightCycle : MonoBehaviour
{
    [SerializeField] private GameManager game;
    [SerializeField] private Light sun;                 // the scene's Directional Light (Lighting > Sun Source)
    [SerializeField] private Light moon;                // optional: a second, dim bluish directional light

    [Header("Sun path")]
    [Tooltip("Sun height at dusk and dawn, degrees above the horizon.")]
    [SerializeField] private float edgeElevation = 20f;
    [Tooltip("How far below the horizon the sun goes at midnight, degrees (negative).")]
    [SerializeField] private float midnightElevation = -35f;
    [Tooltip("Compass direction of the sunset (the sun starts here and ends opposite).")]
    [SerializeField] private float sunsetAzimuth = 250f;
    [SerializeField] private float sunMaxIntensity = 1.2f;
    [Tooltip("How dark it is over the shift: 0 = dusk/dawn light, 1 = midnight. Keep it low for longer " +
         "to make most of the shift brighter. Everything else (sun, moon, colours) follows it.")]
    [SerializeField]
    private AnimationCurve darkness = new AnimationCurve(
    new Keyframe(0f, 0f), new Keyframe(0.35f, 0.45f), new Keyframe(0.5f, 1f),
    new Keyframe(0.65f, 0.45f), new Keyframe(1f, 0f));

    [Header("Moon")]
    [SerializeField] private float moonMaxIntensity = 0.35f;

    [Header("Colours over the shift (left = dusk, middle = midnight, right = dawn)")]
    [SerializeField] private Gradient sunColor = MakeGradient(
        (0f, new Color(1.00f, 0.55f, 0.30f)), (0.2f, new Color(0.90f, 0.35f, 0.25f)),
        (0.8f, new Color(1.00f, 0.55f, 0.40f)), (1f, new Color(1.00f, 0.75f, 0.55f)));
    [SerializeField] private Gradient ambientColor = MakeGradient(
        (0f, new Color(0.45f, 0.38f, 0.40f)), (0.25f, new Color(0.15f, 0.16f, 0.25f)),
        (0.5f, new Color(0.13f, 0.15f, 0.24f)), (0.75f, new Color(0.15f, 0.16f, 0.25f)),
        (1f, new Color(0.50f, 0.45f, 0.45f)));
    [SerializeField] private Gradient fogColor = MakeGradient(
        (0f, new Color(0.75f, 0.55f, 0.45f)), (0.25f, new Color(0.20f, 0.22f, 0.32f)),
        (0.5f, new Color(0.12f, 0.14f, 0.22f)), (0.75f, new Color(0.20f, 0.22f, 0.32f)),
        (1f, new Color(0.80f, 0.70f, 0.60f)));
    [Tooltip("Skybox brightness (_Exposure) over the shift.")]
    [SerializeField] private AnimationCurve skyExposure = new AnimationCurve(
        new Keyframe(0f, 1.3f), new Keyframe(0.5f, 0.35f), new Keyframe(1f, 1.3f));

    [Header("Tuning")]
    [Tooltip("Tick to preview any time of night in Play mode with the slider below.")]
    [SerializeField] private bool usePreview = false;
    [SerializeField, Range(0f, 1f)] private float preview = 0.5f;

    private Material sky;   // our own copy, so Play mode never edits the skybox asset on disk

    private void Awake()
    {
        if (game == null || sun == null)
        {
            Debug.LogError("DayNightCycle: assign GameManager and the sun (Directional Light).", this);
            enabled = false;
            return;
        }
        RenderSettings.ambientMode = AmbientMode.Flat;      // ambient from ambientColor, updated every frame
        if (RenderSettings.skybox != null)
        {
            sky = new Material(RenderSettings.skybox);
            RenderSettings.skybox = sky;
        }
    }

    private void Update()
    {
        float p = usePreview ? preview : ShiftProgress();
        float night = Mathf.Clamp01(darkness.Evaluate(p));  // 0 at dusk and dawn, 1 at midnight

        // Position on the colour gradients: they run dusk (0) -> midnight (0.5) -> dawn (1).
        // Following the darkness (not the clock) keeps the colours in step with how dark it is.
        float u = p < 0.5f ? night * 0.5f : 1f - night * 0.5f;

        // Sun: from the west at p=0, under the ground, to the east at p=1.
        float elevation = Mathf.Lerp(edgeElevation, midnightElevation, night);
        float azimuth = sunsetAzimuth + 180f * p;
        sun.transform.rotation = Quaternion.Euler(elevation, azimuth, 0f);
        sun.color = sunColor.Evaluate(u);
        sun.intensity = sunMaxIntensity * Mathf.Clamp01((elevation + 4f) / (edgeElevation + 4f));   // fades out just below the horizon

        if (moon != null)
            moon.intensity = moonMaxIntensity * night;

        RenderSettings.ambientLight = ambientColor.Evaluate(u);
        RenderSettings.fogColor = fogColor.Evaluate(u);
        if (sky != null && sky.HasProperty("_Exposure"))
            sky.SetFloat("_Exposure", skyExposure.Evaluate(u));
    }

    private float ShiftProgress()
    {
        float total = game.Elapsed + game.TimeRemaining;    // = shift length
        return total > 0f ? Mathf.Clamp01(game.Elapsed / total) : 0f;
    }

    private static Gradient MakeGradient(params (float t, Color c)[] keys)
    {
        var colors = new GradientColorKey[keys.Length];
        for (int i = 0; i < keys.Length; i++) colors[i] = new GradientColorKey(keys[i].c, keys[i].t);
        var g = new Gradient();
        g.SetKeys(colors, new[] { new GradientAlphaKey(1f, 0f), new GradientAlphaKey(1f, 1f) });
        return g;
    }
}
