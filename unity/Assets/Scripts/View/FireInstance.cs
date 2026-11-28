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
    [SerializeField] private Light glow;            // optional
    [SerializeField] private AudioSource crackle;   // optional

    [Tooltip("Uniform scale of this GameObject for strength 1..5 (1–2 small, 3–4 medium, 5 big).")]
    [SerializeField] private float[] sizeForStrength = { 3f, 3f, 7f, 7f, 12f };

    // Values set up in the prefab, so SetStrength scales from them instead of compounding.
    private float baseLight, baseVolume;   // light and sound are set up for a medium fire

    private void Awake()
    {
        if (glow != null) baseLight = glow.intensity;
        if (crackle != null) baseVolume = crackle.volume;
    }

    public void SetStrength(int strength)
    {
        int i = Mathf.Clamp(strength, 1, sizeForStrength.Length) - 1;
        float size = sizeForStrength[i];

        transform.localScale = Vector3.one * size;          // scales the whole fire: particles, light, all of it

        float relative = size / sizeForStrength[2];          // 1.0 for a medium fire
        if (glow != null) glow.intensity = baseLight * relative;
        if (crackle != null) crackle.volume = Mathf.Clamp01(baseVolume * relative);
    }
}
