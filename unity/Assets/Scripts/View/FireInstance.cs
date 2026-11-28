// FireInstance.cs — Ahmad (design doc, section 14).
//
// One visible fire: smoke particles, an orange glow light and a crackle sound, sized by strength.
// PanoramaView creates one on OnFireStarted, calls SetStrength on OnFireChanged, destroys it on OnFireOut.
//
// Size steps are deliberately coarse (section 14): you can tell small / medium / big from the camera,
// but the exact strength 1–5 still needs the LED bar.

using UnityEngine;

public class FireInstance : MonoBehaviour
{
    [SerializeField] private ParticleSystem smoke;
    [SerializeField] private Light glow;            // optional
    [SerializeField] private AudioSource crackle;   // optional

    [Tooltip("Visual size for strength 1..5. Coarse on purpose: 1–2 small, 3–4 medium, 5 big.")]
    [SerializeField] private float[] sizeForStrength = { 0.6f, 0.6f, 1.0f, 1.0f, 1.6f };

    // Values set up in the prefab, so SetStrength scales from them instead of compounding.
    private float baseSize, baseRate, baseLight, baseVolume;

    private void Awake()
    {
        if (smoke != null)
        {
            baseSize = smoke.main.startSizeMultiplier;
            baseRate = smoke.emission.rateOverTimeMultiplier;
        }
        if (glow != null) baseLight = glow.intensity;
        if (crackle != null) baseVolume = crackle.volume;
    }

    public void SetStrength(int strength)
    {
        int i = Mathf.Clamp(strength, 1, sizeForStrength.Length) - 1;
        float k = sizeForStrength[i];

        if (smoke != null)
        {
            var main = smoke.main;              // these are structs that write through to the particle system
            main.startSizeMultiplier = baseSize * k;
            var emission = smoke.emission;
            emission.rateOverTimeMultiplier = baseRate * k;
        }
        if (glow != null) glow.intensity = baseLight * k;
        if (crackle != null) crackle.volume = Mathf.Clamp01(baseVolume * k);
    }
}
