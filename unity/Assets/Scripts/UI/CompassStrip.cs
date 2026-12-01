// CompassStrip.cs — Ahmad (design doc, section 14: HUD).
//
// A horizontal compass bar for the tower view:
//   - a fixed centre notch (where the camera points) — a separate UI image you place in the middle;
//   - 11 sector-boundary notches (?90°, ?72°, ..., +90°) that slide as the camera pans;
//   - 10 sector labels, one between each pair of notches, with the sector in view highlighted.
//
// Position of anything on the strip:  x = (its angle ? camera yaw) × (strip width / visibleDegrees)
// so the centre of the strip is always the camera's direction. Uses PanoramaView.Yaw (the smoothed
// yaw, ?90..+90 around the valley centre), so the strip moves exactly like the view.
//
// Setup: notchTemplate and labelTemplate are children you style in the editor (anchored to the
// strip's centre, pivot centre). They are hidden and cloned at start. Put a RectMask2D on the
// strip so notches outside it are clipped.

using TMPro;
using UnityEngine;

public class CompassStrip : MonoBehaviour
{
    [SerializeField] private PanoramaView panorama;
    [Tooltip("Optional: only needed if Show Frequency is on.")]
    [SerializeField] private RadioTuning radio;

    [Header("Strip")]
    [Tooltip("The visible area. Defaults to this object's RectTransform.")]
    [SerializeField] private RectTransform strip;
    [Tooltip("Degrees of view the strip's width represents. 90 = about five sectors.")]
    [SerializeField] private float visibleDegrees = 90f;

    [Header("Templates (children, cloned at start)")]
    [SerializeField] private RectTransform notchTemplate;
    [SerializeField] private TMP_Text labelTemplate;
    [Tooltip("The two end notches (edges of the panorama) are this many times wider.")]
    [SerializeField] private float edgeNotchWidth = 2f;

    [Header("Crew on the way (optional)")]
    [Tooltip("Leave empty to turn the crew markers off.")]
    [SerializeField] private Dispatch dispatch;
    [Tooltip("Child text styled in the editor (e.g. under the sector number). Cloned once per sector.")]
    [SerializeField] private TMP_Text crewTemplate;
    [Tooltip("Ground crew, Helicopter, Air tanker: same colours as the card frames.")]
    [SerializeField]
    private Color[] crewColors =
    {
        new Color32(0x6B, 0x7D, 0x3A, 0xFF),
        new Color32(0xC0, 0x8A, 0x2E, 0xFF),
        new Color32(0xA8, 0x45, 0x2F, 0xFF)
    };

    [Header("Labels")]
    [SerializeField] private bool showFrequency = false;
    [SerializeField] private Color labelColor = Color.white;
    [SerializeField] private Color currentSectorColor = new Color(1f, 0.8f, 0.2f);

    private const float HalfSweep = 90f;                                  // same as PanoramaView
    private const float SectorWidth = 2f * HalfSweep / PanoramaView.SectorCount;   // 18°

    private RectTransform[] notches;
    private TMP_Text[] labels;
    private TMP_Text[] crewMarkers;   // one per sector, null if crew markers are off

    private void Awake()
    {
        if (strip == null) strip = (RectTransform)transform;
        if (panorama == null || notchTemplate == null || labelTemplate == null)
        {
            Debug.LogError("CompassStrip: assign PanoramaView, the notch template and the label template.", this);
            enabled = false;
            return;
        }
        Build();
    }

    // Clone one notch per sector boundary and one label per sector, then hide the templates.
    private void Build()
    {
        int n = PanoramaView.SectorCount;

        notches = new RectTransform[n + 1];
        for (int i = 0; i <= n; i++)
        {
            notches[i] = Instantiate(notchTemplate, notchTemplate.parent);
            notches[i].name = $"Notch {i}";
            notches[i].gameObject.SetActive(true);
            if (i == 0 || i == n)   // edges of the panorama: thicker
            {
                Vector2 size = notches[i].sizeDelta;
                size.x *= edgeNotchWidth;
                notches[i].sizeDelta = size;
            }
        }

        labels = new TMP_Text[n];
        for (int i = 0; i < n; i++)
        {
            labels[i] = Instantiate(labelTemplate, labelTemplate.transform.parent);
            labels[i].name = $"Label {i}";
            labels[i].gameObject.SetActive(true);
            labels[i].text = (showFrequency && radio != null)
                ? $"{i+1}\n<size=70%>{radio.FrequencyOf(i):0.0}</size>"
                : (i+1).ToString();
        }

        if (dispatch != null && crewTemplate != null)
        {
            crewMarkers = new TMP_Text[n];
            for (int i = 0; i < n; i++)
            {
                crewMarkers[i] = Instantiate(crewTemplate, crewTemplate.transform.parent);
                crewMarkers[i].name = $"Crew {i}";
                crewMarkers[i].gameObject.SetActive(false);   // shown only while a crew travels there
            }
        }
        if (crewTemplate != null) crewTemplate.gameObject.SetActive(false);

        notchTemplate.gameObject.SetActive(false);
        labelTemplate.gameObject.SetActive(false);
    }

    // LateUpdate: after PanoramaView.Update has moved the camera this frame.
    private void LateUpdate()
    {
        float pixelsPerDegree = strip.rect.width / visibleDegrees;
        float yaw = panorama.Yaw;

        for (int i = 0; i < notches.Length; i++)
        {
            float angle = -HalfSweep + i * SectorWidth;              // boundary between sectors i-1 and i
            SetX(notches[i], (angle - yaw) * pixelsPerDegree);
        }

        int current = panorama.CurrentSector;
        for (int i = 0; i < labels.Length; i++)
        {
            float angle = -HalfSweep + (i + 0.5f) * SectorWidth;     // middle of sector i
            SetX(labels[i].rectTransform, (angle - yaw) * pixelsPerDegree);
            labels[i].color = (i == current) ? currentSectorColor : labelColor;


            if (crewMarkers != null)
            {
                bool travelling = dispatch.TryGetCrewInTransit(i, out CardType card, out float secondsLeft);
                crewMarkers[i].gameObject.SetActive(travelling);
                if (travelling)
                {
                    SetX(crewMarkers[i].rectTransform, (angle - yaw) * pixelsPerDegree);
                    crewMarkers[i].text = $"→{Mathf.CeilToInt(secondsLeft)}"; int c = (int)card - 1;   // Ground = 1 -> colour 0
                    if (c >= 0 && c < crewColors.Length) crewMarkers[i].color = crewColors[c];
                }
            }
        }
    }

    private static void SetX(RectTransform rt, float x)
    {
        Vector2 p = rt.anchoredPosition;
        p.x = x;
        rt.anchoredPosition = p;
    }
}