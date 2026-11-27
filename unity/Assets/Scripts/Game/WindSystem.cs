// WindSystem.cs
// Owner: Saad. Holds the current wind and shifts it to a new random value
// every T3 seconds (T3 shrinks over the shift, see GameConfig).
//
// Wind is -1 to 1. Negative = blowing toward lower sectors (left),
// positive = toward higher sectors (right). |wind| below the calm
// threshold counts as calm.
//
// This class does not run its own clock. GameManager calls StartShift()
// when a shift begins and Tick() every frame while the game is Running,
// so pausing the game pauses the wind with no extra work.

using System;
using UnityEngine;

public class WindSystem : MonoBehaviour
{
    [SerializeField] private GameConfig config;

    //Current wind, -1 (full left) to 1 (full right).
    public float Wind { get; private set; }

    //Wind strength 0..1, ignoring direction.
    public float Strength01 => Mathf.Abs(Wind);

    public bool IsCalm => Strength01 < config.calmThreshold;

    //-1 = toward lower sectors, +1 = toward higher sectors, 0 = calm.
    public int Direction => IsCalm ? 0 : (Wind < 0f ? -1 : 1);

    //Raised every time the wind changes to a new value (not at shift start).
    public event Action OnWindShift;

    private float timeToNextShift;

    private void Awake()
    {
        if (config == null)
            Debug.LogError("WindSystem: assign the GameConfig asset in the Inspector.", this);
    }

    //Call once when a shift begins. Wind starts calm.
    public void StartShift()
    {
        Wind = 0f;
        timeToNextShift = config.RollWindInterval(0f);
    }

    //Call every frame while Running. dt in seconds, progress01 = shift progress 0..1.
    public void Tick(float dt, float progress01)
    {
        timeToNextShift -= dt;
        if (timeToNextShift <= 0f)
        {
            Shift();
            timeToNextShift = config.RollWindInterval(progress01);
        }
    }

    //Picks a new random wind now. Also handy for testing.
    [ContextMenu("Force wind shift")]
    public void Shift()
    {
        Wind = UnityEngine.Random.Range(-1f, 1f);
        OnWindShift?.Invoke();
    }
}