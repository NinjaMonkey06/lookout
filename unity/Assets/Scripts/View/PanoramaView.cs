// PanoramaView.cs — Ahmad (design doc, sections 7 and 14).
//
// The tower camera. Turns ControllerLink.Pan01 / Zoom01 into where the camera looks,
// works out which sector is in view, and shows a FireInstance for every burning sector.
//
//   Pan01  0..1  -> yaw  −90°..+90° around the valley centre (0 = far left, like sector 0)
//   Zoom01 0..1  -> zoom 1×..zoomMax (GameConfig), field of view 60° -> 60°/zoomMax (24° at 2.5×)
//   CurrentSector = clamp(floor((yaw + 90) / 18), 0, 9)   (10 slices of 18°)
//
// Put this on the tower Camera. Set "Centre Yaw" to the world direction of the valley's middle
// (the line between sectors 4 and 5); the Scene view draws the 10 sector slices from the camera
// so you can place spawn points inside the right slice.

using System;
using UnityEngine;

public class PanoramaView : MonoBehaviour
{
    public const int SectorCount = 10;
    const float HalfSweep = 90f;                       // yaw goes from −90° to +90°
    const float SectorWidth = 2f * HalfSweep / SectorCount;   // 18°

    [Header("References")]
    [SerializeField] private ControllerLink link;
    [SerializeField] private GameConfig config;
    [SerializeField] private Camera cam;               // defaults to the Camera on this object

    [Header("Camera")]
    [Tooltip("World yaw (degrees) of the valley's centre line, between sectors 4 and 5.")]
    [SerializeField] private float centreYaw = 0f;
    [Tooltip("Tilt down toward the valley (positive = look down).")]
    [SerializeField] private float pitch = 8f;
    [Tooltip("Field of view at 1× zoom.")]
    [SerializeField] private float baseFov = 60f;
    [Tooltip("Higher = follows the knobs faster. Smooths pot noise.")]
    [SerializeField] private float smoothing = 10f;

    // ---------- Public read-only state ----------
    public int   CurrentSector { get; private set; }
    public float Yaw  { get; private set; }            // smoothed, −90..+90 relative to the centre
    public float CentreYaw => centreYaw;              // world yaw of the valley centre (for the tower cab)
    public float Zoom { get; private set; } = 1f;      // smoothed, 1..zoomMax

    // =====================================================================
    // Camera
    // =====================================================================

    private void Awake()
    {
        if (cam == null) cam = GetComponent<Camera>();
        if (link == null || config == null || cam == null)
            Debug.LogError("PanoramaView: assign ControllerLink and GameConfig, and put it on a Camera.", this);
    }

    private void Update()
    {
        if (link == null || config == null || cam == null) return;   // error already logged in Awake

        // Targets straight from the knobs.
        float targetYaw  = Mathf.Lerp(-HalfSweep, HalfSweep, link.Pan01);
        float targetZoom = Mathf.Lerp(1f, config.zoomMax, link.Zoom01);

        // Exponential smoothing: move a fixed fraction of the way each frame, independent of frame rate.
        // Unscaled time so the view still responds if the game pauses with timeScale = 0.
        float t = 1f - Mathf.Exp(-smoothing * Time.unscaledDeltaTime);
        Yaw  = Mathf.Lerp(Yaw,  targetYaw,  t);
        Zoom = Mathf.Lerp(Zoom, targetZoom, t);

        transform.rotation = Quaternion.Euler(pitch, centreYaw + Yaw, 0f);
        cam.fieldOfView = baseFov / Zoom;              // 60° at 1×, 24° at 2.5×

        CurrentSector = SectorOfYaw(Yaw);              // the sector you actually see
    }

    // Yaw relative to the centre (−90..+90) -> sector 0..9.
    public static int SectorOfYaw(float yaw) =>
        Mathf.Clamp(Mathf.FloorToInt((yaw + HalfSweep) / SectorWidth), 0, SectorCount - 1);

    // Which sector a world position lies in, seen from the tower (used to check spawn points).
    public int SectorOfPoint(Vector3 world)
    {
        Vector3 d = world - transform.position;
        d.y = 0f;
        Vector3 centre = Quaternion.Euler(0f, centreYaw, 0f) * Vector3.forward;
        float yaw = Vector3.SignedAngle(centre, d, Vector3.up);   // + = to the right
        return SectorOfYaw(yaw);
    }

    // Scene view helper: the 11 slice boundaries as lines from the camera (sector 0 on the left).
    private void OnDrawGizmos/*Selected*/()
    {
        Vector3 o = transform.position;
        for (int i = 0; i <= SectorCount; i++)
        {
            float yaw = centreYaw - HalfSweep + i * SectorWidth;
            Vector3 dir = Quaternion.Euler(0f, yaw, 0f) * Vector3.forward;
            Gizmos.color = (i == 0 || i == SectorCount) ? Color.red : Color.yellow;
            Gizmos.DrawLine(o, o + dir * 400f);
        }
    }
}
