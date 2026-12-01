// FireSystem.cs
// Owner: Saad. The 10 sectors, fire spawning and fire spread.
//
// Rules (design doc section 2, plus the decisions agreed with Ahmad):
//  - A new fire starts in a random clear sector every T1 seconds. Strength
//    is drawn from the PMF for the current shift progress.
//  - An unattended fire spreads every T2 seconds while it keeps burning.
//    A new T2 is drawn after each spread, using the wind at that moment.
//  - Spread goes to the downwind neighbour, or a random neighbour when calm.
//  - Spread into a clear sector: new fire with the SAME strength as the source.
//  - Spread into a burning sector: that fire gains +1 strength (max 5).
//  - Spread off either end of the panorama does nothing. The source keeps burning.
//
// Like WindSystem, this has no clock of its own. GameManager calls
// StartShift() once and Tick() every frame while Running.

using System;
using System.Collections.Generic;
using UnityEngine;

public class FireSystem : MonoBehaviour
{
    [SerializeField] private GameConfig config;
    [SerializeField] private WindSystem wind;

    //Per sector. strengths[i] == 0 means the sector is clear.
    private int[] strengths;
    private float[] spreadTimers;
    private float timeToNextFire;

    //Reused lists so Tick does not allocate every frame.
    private readonly List<int> spreading = new List<int>();
    private readonly List<int> clearSectors = new List<int>();

    //A fire appeared in this sector. Read GetStrength(sector) for its size.
    public event Action<int> OnFireStarted;

    //An existing fire changed strength (merge). Arguments: sector, new strength.
    public event Action<int, int> OnFireChanged;

    //The fire in this sector is gone.
    public event Action<int> OnFireOut;

    public int SectorCount => strengths.Length;

    private void Awake()
    {
        if (config == null || wind == null)
            Debug.LogError("FireSystem: assign GameConfig and WindSystem in the Inspector.", this);

        int n = config != null ? config.sectorCount : 10;
        strengths = new int[n];
        spreadTimers = new float[n];
    }



    //Fire strength 1..5 in a sector, or 0 if clear (or the sector does not exist).
    public int GetStrength(int sector) => InRange(sector) ? strengths[sector] : 0;

    public bool IsBurning(int sector) => GetStrength(sector) > 0;

    public int BurningCount
    {
        get
        {
            int count = 0;
            for (int i = 0; i < strengths.Length; i++)
                if (strengths[i] > 0) count++;
            return count;
        }
    }

    //Forest meter drain per second from all burning fires combined.
    public float TotalDrainPerSecond
    {
        get
        {
            float total = 0f;
            for (int i = 0; i < strengths.Length; i++)
                total += config.DrainFor(strengths[i]);
            return total;
        }
    }



    //Call once when a shift begins. Clears every sector and schedules the first fire.
    public void StartShift()
    {
        for (int i = 0; i < strengths.Length; i++)
            if (strengths[i] > 0) Extinguish(i);

        timeToNextFire = config.firstFireDelay.Random();
    }

    //Call every frame while Running. dt in seconds, progress01 = shift progress 0..1.
    public void Tick(float dt, float progress01)
    {
        // 1. New fires.
        timeToNextFire -= dt;
        if (timeToNextFire <= 0f)
        {
            SpawnRandomFire(progress01);
            timeToNextFire = config.RollFireInterval(progress01);
        }

        // 2. Spread. Two phases so a fire that just spread or merged this
        //    frame cannot change the order of the others.
        spreading.Clear();
        for (int i = 0; i < strengths.Length; i++)
        {
            if (strengths[i] <= 0) continue;
            spreadTimers[i] -= dt;
            if (spreadTimers[i] <= 0f) spreading.Add(i);
        }
        for (int k = 0; k < spreading.Count; k++)
            Spread(spreading[k]);
    }

    //Puts out the fire in a sector (Dispatch calls this). Returns false if it was already clear.
    public bool Extinguish(int sector)
    {
        if (!IsBurning(sector)) return false;
        strengths[sector] = 0;
        spreadTimers[sector] = 0f;
        OnFireOut?.Invoke(sector);
        return true;
    }



    private bool InRange(int sector) => sector >= 0 && sector < strengths.Length;

    [ContextMenu("Spawn random fire (test)")]
    private void SpawnRandomFireForTest() => SpawnRandomFire(0f);

    private void SpawnRandomFire(float progress01)
    {
        if (BurningCount >= config.maxFiresForNewSpawn) return;   // anti-snowball: let the player catch up
        clearSectors.Clear();
        for (int i = 0; i < strengths.Length; i++)
            if (strengths[i] == 0) clearSectors.Add(i);

        if (clearSectors.Count == 0) return; // everything already burning

        int sector = clearSectors[UnityEngine.Random.Range(0, clearSectors.Count)];
        Ignite(sector, config.RollStrength(progress01));
    }

    private void Ignite(int sector, int strength)
    {
        strengths[sector] = strength;
        spreadTimers[sector] = config.RollSpreadDelay(strength, wind.Strength01);
        OnFireStarted?.Invoke(sector);
    }

    private void Spread(int source)
    {
        int sourceStrength = strengths[source];

        // New T2 for the source, drawn with the wind as it is right now.
        spreadTimers[source] = config.RollSpreadDelay(sourceStrength, wind.Strength01);

        int dir = wind.Direction;
        if (dir == 0) dir = UnityEngine.Random.value < 0.5f ? -1 : 1;

        int target = source + dir;
        if (!InRange(target)) return; // off the edge: nothing happens

        if (strengths[target] == 0)
        {
            Ignite(target, sourceStrength);
        }
        else
        {
            int merged = Mathf.Min(GameConfig.StrengthLevels, strengths[target] + 1);
            if (merged != strengths[target])
            {
                strengths[target] = merged;
                OnFireChanged?.Invoke(target, merged);
            }
        }
    }
}