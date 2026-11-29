// GameManager.cs
// Owner: Saad. Runs the shift: state, clock, forest meter, win and lose,
// pause and disconnect handling. It is the only script that ticks the
// game systems (wind, fire, dispatch).
//
// It knows nothing about ControllerLink. ControllerBridge connects the two:
//   card tap      -> HandleCardTap(card)
//   pause button  -> TogglePause()
//   connection    -> SetConnected(bool)
//
// States (same numbers as the packet): Menu, Running, Paused, Ended.
//  - The shift only advances while Running. Pausing freezes everything.
//  - Losing the controller while Running pauses the game. When it comes
//    back the game STAYS paused until the player resumes (pause button on
//    the controller, or the Resume button in Ahmad's UI calling Resume()).
//  - Lose: meter reaches 0. Win: timer reaches 0 with meter above 0.
//  - After Ended the game stays on the end screen until something calls
//    StartShift() again (Ahmad's end-screen button).

using System;
using UnityEngine;

public class GameManager : MonoBehaviour
{
    [SerializeField] private GameConfig config;
    [SerializeField] private WindSystem wind;
    [SerializeField] private FireSystem fire;
    [SerializeField] private Dispatch dispatch;

    [Tooltip("Start a shift as soon as the scene loads. Turn off once the menu screen starts games.")]
    [SerializeField] private bool autoStart = true;

    [Tooltip("Testing only: runs the game this many times faster. Keep at 1 for real play.")]
    [SerializeField, Range(1f, 20f)] private float debugSpeed = 1f;

    public GameState State { get; private set; } = GameState.Menu;

    //Forest health, 0 to startingMeter (100).
    public float Meter { get; private set; }
                 
    //Forest health as 0..1, for a fill bar.
    public float Meter01 => config.startingMeter > 0f ? Mathf.Clamp01(Meter / config.startingMeter) : 0f;

    //Seconds played this shift.
    public float Elapsed { get; private set; }

    public float TimeRemaining => Mathf.Max(0f, config.shiftLength - Elapsed);

    //True if the last finished shift was won.
    public bool Won { get; private set; }

    //Is the controller connected (or the keyboard fallback active)?
    //Starts true, so a first report of "not connected" counts as a disconnect and pauses.
    public bool Connected { get; private set; } = true;

    //True while the total drain is at or above the alarm threshold. Only while Running.
    public bool Alarm => State == GameState.Running && fire.TotalDrainPerSecond >= config.alarmThreshold;

    public event Action<GameState> OnStateChanged;

    //The shift ended. true = won, false = lost.
    public event Action<bool> OnGameEnded;

    private void Awake()
    {
        if (config == null || wind == null || fire == null || dispatch == null)
            Debug.LogError("GameManager: assign GameConfig, WindSystem, FireSystem and Dispatch in the Inspector.", this);
        Meter = config != null ? config.startingMeter : 100f;
    }

    private void Start()
    {
        if (autoStart) StartShift();
    }

    private void Update()
    {
        if (State != GameState.Running) return;

        // Cap dt so a hitch (alt-tab, scene load) cannot jump the simulation.
        float dt = Mathf.Min(Time.deltaTime, 0.1f) * debugSpeed;

        Elapsed += dt;
        float progress = config.Progress01(Elapsed);

        wind.Tick(dt, progress);   // wind first, so fire spreads with the current wind
        fire.Tick(dt, progress);
        dispatch.Tick(dt);

        Meter = Mathf.Max(0f, Meter - fire.TotalDrainPerSecond * dt);

        // Lose is checked first: meter at 0 beats the timer ending on the same frame.
        if (Meter <= 0f) End(false);
        else if (Elapsed >= config.shiftLength) End(true);
    }

    

    //Starts (or restarts) a shift from the beginning, from any state.
    public void StartShift()
    {
        Elapsed = 0f;
        Meter = config.startingMeter;
        Won = false;

        wind.StartShift();
        fire.StartShift();
        dispatch.StartShift();

        SetState(GameState.Running);
    }

    //Running to Paused. Does nothing in any other state.
    public void Pause()
    {
        if (State == GameState.Running) SetState(GameState.Paused);
    }

    //Paused to Running. Not allowed while the controller is disconnected.
    public void Resume()
    {
        if (State == GameState.Paused && Connected) SetState(GameState.Running);
    }

    //The controller's pause button: pauses while running, resumes while paused,
    //and starts a new shift from the end screen (the game has no on-screen buttons).
    public void TogglePause()
    {
        if (State == GameState.Running) Pause();
        else if (State == GameState.Paused) Resume();
        else if (State == GameState.Ended) StartShift();
    }

    //Card taps count only while Running.
    public void HandleCardTap(CardType card)
    {
        if (State == GameState.Running) dispatch.HandleCardTap(card);
    }

    /// <summary>Report the link state. Calling it every frame is fine, it only acts on a change.
    public void SetConnected(bool connected)
    {
        if (connected == Connected) return;
        Connected = connected;
        if (!connected) Pause(); // reconnecting does NOT resume: the player does that
    }

    

    private void End(bool won)
    {
        Won = won;
        SetState(GameState.Ended);
        OnGameEnded?.Invoke(won);
    }

    private void SetState(GameState next)
    {
        if (State == next) return;
        State = next;
        OnStateChanged?.Invoke(next);
    }
}