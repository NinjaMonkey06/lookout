// PsxRenderer.cs — Ahmad (design doc, section 14: PSX look).
//
// Renders the tower camera into a small RenderTexture (e.g. 240 px tall) and shows it full screen
// with point filtering, so every rendered pixel becomes a chunky block. The HUD canvas draws on top
// at full resolution, so text stays sharp.
//
// Put this on the Main Camera. Assign a RawImage that fills the screen on a canvas BELOW the HUD.
// The texture is rebuilt if the window size changes, keeping the screen's aspect ratio.

using UnityEngine;
using UnityEngine.UI;

public class PsxRenderer : MonoBehaviour
{
    [SerializeField] private Camera cam;                  // defaults to the Camera on this object
    [SerializeField] private RawImage screen;             // full-screen RawImage that shows the result
    [Tooltip("Vertical resolution of the 3D view. 240 = PS1-like, 360 = softer, 180 = very chunky.")]
    [SerializeField] private int targetHeight = 240;

    private RenderTexture rt;
    private int lastWidth, lastHeight, lastTarget;

    private void OnEnable()
    {
        if (cam == null) cam = GetComponent<Camera>();
        if (cam == null || screen == null)
        {
            Debug.LogError("PsxRenderer: put it on a Camera and assign the full-screen RawImage.", this);
            enabled = false;
            return;
        }
        Rebuild();
    }

    private void Update()
    {
        // Rebuild when the window (or Game view) is resized, or targetHeight is changed in the Inspector.
        if (Screen.width != lastWidth || Screen.height != lastHeight || targetHeight != lastTarget)
            Rebuild();
    }

    private void Rebuild()
    {
        lastWidth = Screen.width;
        lastHeight = Screen.height;
        lastTarget = targetHeight;

        int h = Mathf.Max(16, targetHeight);
        int w = Mathf.Max(16, Mathf.RoundToInt(h * (float)lastWidth / Mathf.Max(1, lastHeight)));

        Release();
        rt = new RenderTexture(w, h, 24)       // 24-bit depth buffer so 3D sorting still works
        {
            name = "PSX view",
            filterMode = FilterMode.Point,      // no smoothing: hard pixel edges
        };
        rt.Create();

        cam.targetTexture = rt;
        screen.texture = rt;
    }

    private void OnDisable()
    {
        Release();
        if (cam != null) cam.targetTexture = null;   // back to normal full-resolution rendering
        if (screen != null) screen.texture = null;
    }

    private void Release()
    {
        if (rt == null) return;
        if (cam != null && cam.targetTexture == rt) cam.targetTexture = null;
        rt.Release();
        Destroy(rt);
        rt = null;
    }
}
