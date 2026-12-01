// TowerCab.cs — Ahmad (design doc, section 14: the tower view).
//
// Builds a closed lookout cab around the camera out of simple boxes:
//   - 10 window panes, one per sector, with a post on every sector boundary (11 posts, 18° apart);
//   - a solid wall below each window (with a small sill ledge) and above it, floor to ceiling;
//   - solid walls all the way round the back, past ±90°;
//   - a floor and a ceiling.
// So the only way to see out is through the 10 sector windows. Posts sit exactly on sector
// boundaries and spawn points sit inside sectors, so posts never hide a fire.
//
// Put this on an empty GameObject at the Main Camera's position (NOT a child of the camera: the cab
// stays still while the camera turns). Right-click the component > Rebuild to see it in the Scene
// view; it also builds itself at Play if it has no children yet.
//
// Vertical placement: the camera looks down by PanoramaView's pitch (8°), so the centre of the view
// meets the windows at about -radius * tan(pitch) = -0.22 m. Sill Top and Roof Bottom default to a
// window centred there.

using UnityEngine;
using UnityEngine.Rendering;

public class TowerCab : MonoBehaviour
{
    [SerializeField] private PanoramaView panorama;      // for the valley direction (centre yaw)
    [SerializeField] private Material frameMaterial;     // posts, sills, roof edge
    [SerializeField] private Material wallMaterial;      // walls, floor, ceiling (defaults to frameMaterial)

    [Header("Size (metres, relative to the camera)")]
    [SerializeField] private float radius = 1.6f;        // distance from the camera to the windows
    [SerializeField] private float sillTop = -0.9f;      // bottom edge of the window glass
    [SerializeField] private float roofBottom = 0.45f;   // top edge of the window glass
    [SerializeField] private float floorY = -2.0f;       // floor height (below the camera)
    [SerializeField] private float ceilingY = 1.4f;      // ceiling height (above the camera)
    [SerializeField] private float postWidth = 0.05f;
    [SerializeField] private float edgePostWidth = 0.12f;  // the two posts at ±90°
    [SerializeField] private float depth = 0.08f;        // thickness of posts and walls
    [Tooltip("How many sectors each window spans: 1 (10 windows), 2 (5 windows) or 5 (2 windows).")]
    [SerializeField] private int sectorsPerWindow = 2;

    private const int Sectors = PanoramaView.SectorCount;
    private const float HalfSweep = 90f;
    private const float SectorWidth = 2f * HalfSweep / Sectors;   // 18°
    private const int BackPieces = 12;                            // 180° of back wall in 15° pieces

    private void Awake()
    {
        if (transform.childCount == 0) Rebuild();
    }

    [ContextMenu("Rebuild")]
    public void Rebuild()
    {
        // Remove the old pieces (works in Edit mode and Play mode).
        for (int i = transform.childCount - 1; i >= 0; i--)
        {
            GameObject child = transform.GetChild(i).gameObject;
            if (Application.isPlaying) Destroy(child); else DestroyImmediate(child);
        }

        Material wall = wallMaterial != null ? wallMaterial : frameMaterial;
        float centre = panorama != null ? panorama.CentreYaw : 0f;

        // ---- Window side: windows over the 180° panorama, posts on sector boundaries ----
        int spw = Mathf.Clamp(sectorsPerWindow, 1, Sectors);
        if (Sectors % spw != 0) spw = 1;                       // must divide 10 evenly
        int windows = Sectors / spw;
        float paneAngle = SectorWidth * spw;
        float paneChord = 2f * radius * Mathf.Sin(paneAngle * 0.5f * Mathf.Deg2Rad) + 0.01f;
        float paneDist = radius * Mathf.Cos(paneAngle * 0.5f * Mathf.Deg2Rad);
        for (int i = 0; i < windows; i++)
        {
            float yaw = centre - HalfSweep + (i + 0.5f) * paneAngle;
            Box($"Lower {i}", yaw, paneDist, (floorY + sillTop - 0.005f) / 2f, new Vector3(paneChord, sillTop - 0.005f - floorY, depth), wall);
            Box($"Sill {i}", yaw, paneDist - depth * 1.5f, sillTop - 0.03f, new Vector3(paneChord, 0.06f, depth * 3f), frameMaterial);
            Box($"Upper {i}", yaw, paneDist, (roofBottom + ceilingY) / 2f, new Vector3(paneChord, ceilingY - roofBottom, depth), frameMaterial);
        }
        for (int i = 0; i <= windows; i++)
        {
            float yaw = centre - HalfSweep + i * paneAngle;
            float w = (i == 0 || i == windows) ? edgePostWidth : postWidth;
            Box($"Post {i}", yaw, radius, (sillTop + roofBottom) / 2f, new Vector3(w, roofBottom - sillTop, depth), frameMaterial);
        }

        // ---- Back: solid wall all the way round, floor to ceiling ----
        float step = 180f / BackPieces;
        float backChord = 2f * radius * Mathf.Sin(step * 0.5f * Mathf.Deg2Rad) + 0.02f;
        float backDist = radius * Mathf.Cos(step * 0.5f * Mathf.Deg2Rad);
        for (int k = 0; k < BackPieces; k++)
        {
            float yaw = centre + HalfSweep + (k + 0.5f) * step;   // from +90° round the back to +270° (= -90°)
            Box($"Back {k}", yaw, backDist, (floorY + ceilingY) / 2f, new Vector3(backChord, ceilingY - floorY, depth), wall);
        }

        // ---- Floor and ceiling ----
        float span = radius * 2f + 0.4f;
        Flat("Floor", floorY - depth / 2f, span, wall);
        Flat("Ceiling", ceilingY + depth / 2f, span, wall);
    }

    // A box facing the camera at the given yaw, horizontal distance and height.
    private void Box(string name, float yaw, float distance, float height, Vector3 size, Material mat)
    {
        Quaternion facing = Quaternion.Euler(0f, yaw, 0f);
        Make(name, facing * Vector3.forward * distance + Vector3.up * height, facing, size, mat);
    }

    // A flat square slab centred on the camera (floor or ceiling).
    private void Flat(string name, float height, float span, Material mat)
    {
        Make(name, Vector3.up * height, Quaternion.identity, new Vector3(span, depth, span), mat);
    }

    private void Make(string name, Vector3 localPos, Quaternion localRot, Vector3 size, Material mat)
    {
        GameObject go = GameObject.CreatePrimitive(PrimitiveType.Cube);
        go.name = name;
        Collider col = go.GetComponent<Collider>();
        if (Application.isPlaying) Destroy(col); else DestroyImmediate(col);

        go.transform.SetParent(transform, false);
        go.transform.localPosition = localPos;
        go.transform.localRotation = localRot;
        go.transform.localScale = size;

        var r = go.GetComponent<MeshRenderer>();
        if (mat != null) r.sharedMaterial = mat;
        r.shadowCastingMode = ShadowCastingMode.Off;   // the cab never shades the valley
        r.receiveShadows = false;                       // no shadow flicker on the cab
    }
}
