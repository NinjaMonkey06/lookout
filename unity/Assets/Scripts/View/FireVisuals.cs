// FireVisuals.cs — Ahmad (design doc, section 14).
//
// Shows FireSystem's fires in the world. FireSystem (Saad) decides which sectors burn and how
// strongly; this class only listens to its events and places, resizes and removes FireInstances:
//   OnFireStarted(sector)           -> spawn a FireInstance on a random spawn point of that sector
//   OnFireChanged(sector, strength) -> rescale it (a merge)
//   OnFireOut(sector)               -> remove it
//
// Setup: put this on any object (e.g. "Fires"). Fill "Sectors" with 10 entries, sector 0 = far left,
// each with 3–5 spawn points at different distances. Select the tower camera to see the sector
// slices in the Scene view; a spawn point in the wrong slice gets a warning when you press Play.

using System;
using UnityEngine;

public class FireVisuals : MonoBehaviour
{
    [SerializeField] private FireSystem fire;
    [SerializeField] private PanoramaView panorama;    // only used to check spawn points
    [SerializeField] private FireInstance firePrefab;
    [Tooltip("One entry per sector, 0 (far left) to 9 (far right). 3–5 points each, at different distances.")]
    [SerializeField] private SectorSpawns[] sectors = new SectorSpawns[PanoramaView.SectorCount];

    [Serializable]
    public class SectorSpawns
    {
        public Transform[] points;
    }

    // The FireInstance shown in each sector, or null. FireSystem has at most one fire per sector.
    private readonly FireInstance[] activeFires = new FireInstance[PanoramaView.SectorCount];

    private void Awake()
    {
        if (fire == null || firePrefab == null)
            Debug.LogError("FireVisuals: assign FireSystem and the FireInstance prefab.", this);
        CheckSpawnPoints();
    }

    private void OnEnable()
    {
        if (fire == null) return;
        fire.OnFireStarted += HandleFireStarted;
        fire.OnFireChanged += HandleFireChanged;
        fire.OnFireOut += HandleFireOut;
    }

    private void OnDisable()
    {
        if (fire == null) return;
        fire.OnFireStarted -= HandleFireStarted;
        fire.OnFireChanged -= HandleFireChanged;
        fire.OnFireOut -= HandleFireOut;
    }

    private void HandleFireStarted(int sector)
    {
        if (firePrefab == null || !HasPoints(sector)) return;
        if (activeFires[sector] != null) Destroy(activeFires[sector].gameObject);   // safety: one per sector

        Transform[] pts = sectors[sector].points;
        Transform p = pts[UnityEngine.Random.Range(0, pts.Length)];   // one fire per sector, so any point is free
        FireInstance f = Instantiate(firePrefab, p.position, p.rotation, p);
        f.SetStrength(fire.GetStrength(sector));
        activeFires[sector] = f;
    }

    private void HandleFireChanged(int sector, int strength)
    {
        if (InRange(sector) && activeFires[sector] != null)
            activeFires[sector].SetStrength(strength);
    }

    private void HandleFireOut(int sector)
    {
        if (!InRange(sector) || activeFires[sector] == null) return;
        Destroy(activeFires[sector].gameObject);
        activeFires[sector] = null;
    }

    private bool InRange(int s) => s >= 0 && s < PanoramaView.SectorCount;

    private bool HasPoints(int s) =>
        InRange(s) && sectors != null && s < sectors.Length && sectors[s] != null &&
        sectors[s].points != null && sectors[s].points.Length > 0;

    // Warn about missing spawn points, or points placed in the wrong slice,
    // so a fire never shows up in a different sector from the one the rules say.
    private void CheckSpawnPoints()
    {
        for (int s = 0; s < PanoramaView.SectorCount; s++)
        {
            if (!HasPoints(s))
            {
                Debug.LogWarning($"FireVisuals: sector {s} has no spawn points; its fires won't be visible.", this);
                continue;
            }
            if (panorama == null) continue;
            foreach (Transform p in sectors[s].points)
            {
                if (p == null) continue;
                int actual = panorama.SectorOfPoint(p.position);
                if (actual != s)
                    Debug.LogWarning($"FireVisuals: spawn point '{p.name}' is listed under sector {s} but sits in sector {actual}.", p);
            }
        }
    }
}