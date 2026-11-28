// GameDebugOverlay.cs
// TEMPORARY debug panel for tuning and testing. Replaces DevTicker.
// It only READS the game (and has a few test buttons); it never ticks
// anything. Remove it, or untick it, before the final build.
//
// Time: the game runs from GameManager. To fast-forward, use GameManager's
// "Debug Speed" slider.

using System.Text;
using UnityEngine;

public class GameDebugOverlay : MonoBehaviour
{
    [SerializeField] private GameManager game;
    [SerializeField] private WindSystem wind;
    [SerializeField] private FireSystem fire;
    [SerializeField] private RadioTuning radio;
    [SerializeField] private Dispatch dispatch;

    [SerializeField] private bool logEvents = true;

    [Tooltip("Only for testing WITHOUT ControllerBridge: shows a radio slider that drives the radio. " +
             "Leave off when the bridge is in the scene, or the two will fight.")]
    [SerializeField] private bool driveRadioFromSlider = false;

    private float radioKnob = 0.05f;

    private void OnEnable()
    {
        if (!logEvents) return;
        wind.OnWindShift += OnWindShift;
        fire.OnFireStarted += OnFireStarted;
        fire.OnFireChanged += OnFireChanged;
        fire.OnFireOut += OnFireOut;
        dispatch.OnCue += OnCue;
        dispatch.OnDenied += OnDenied;
        game.OnStateChanged += OnStateChanged;
        game.OnGameEnded += OnGameEnded;
    }

    private void OnDisable()
    {
        if (wind != null) wind.OnWindShift -= OnWindShift;
        if (fire != null)
        {
            fire.OnFireStarted -= OnFireStarted;
            fire.OnFireChanged -= OnFireChanged;
            fire.OnFireOut -= OnFireOut;
        }
        if (dispatch != null)
        {
            dispatch.OnCue -= OnCue;
            dispatch.OnDenied -= OnDenied;
        }
        if (game != null)
        {
            game.OnStateChanged -= OnStateChanged;
            game.OnGameEnded -= OnGameEnded;
        }
    }

    private void Update()
    {
        if (driveRadioFromSlider) radio.UpdateTuning(radioKnob);
    }

    private string T => $"[{game.Elapsed:F0}s]";

    private void OnWindShift() => Debug.Log($"{T} WIND -> {wind.Wind:F2} (direction {wind.Direction})");
    private void OnFireStarted(int s) => Debug.Log($"{T} FIRE STARTED sector {s}, strength {fire.GetStrength(s)}");
    private void OnFireChanged(int s, int st) => Debug.Log($"{T} FIRE CHANGED sector {s}, strength {st}");
    private void OnFireOut(int s) => Debug.Log($"{T} FIRE OUT sector {s}");
    private void OnCue(Cue cue) => Debug.Log($"{T} CUE -> {cue}");
    private void OnDenied(DenyReason r) => Debug.Log($"{T} DENIED: {r}");
    private void OnStateChanged(GameState s) => Debug.Log($"{T} STATE -> {s}");
    private void OnGameEnded(bool won) =>
        Debug.Log($"{T} GAME ENDED: {(won ? "WON" : "LOST")}, meter {game.Meter:F1}");

    private void OnGUI()
    {
        // Starts at x = 350 so it sits beside ControllerLink's own debug panel (330 wide).
        GUILayout.BeginArea(new Rect(350, 10, 760, 400));

        float drain = fire.TotalDrainPerSecond;
        GUILayout.Label(
            $"State: {game.State}   time left: {game.TimeRemaining:F0}s   meter: {game.Meter:F1}   " +
            $"drain: {drain:F2}/s   {(game.Alarm ? "ALARM" : "")}   {(game.Connected ? "" : "DISCONNECTED")}");
        if (game.State == GameState.Ended)
            GUILayout.Label(game.Won ? "SHIFT ENDED: YOU WON" : "SHIFT ENDED: YOU LOST");

        var sb = new StringBuilder();
        for (int i = 0; i < fire.SectorCount; i++)
        {
            int st = fire.GetStrength(i);
            sb.Append($"[{i}:{(st == 0 ? "-" : st.ToString())}] ");
        }
        GUILayout.Label($"Wind: {wind.Wind:F2}   Sectors: {sb}");
        GUILayout.Label(
            $"RADIO {radio.CurrentFrequency:F2} MHz   tuned sector = {radio.TunedSector}   static = {radio.Static01:F2}");
        GUILayout.Label(
            $"Cooldowns:  ground {dispatch.GetCooldownRemaining(CardType.Ground):F1}s   " +
            $"heli {dispatch.GetCooldownRemaining(CardType.Helicopter):F1}s   " +
            $"tanker {dispatch.GetCooldownRemaining(CardType.AirTanker):F1}s");

        GUILayout.BeginHorizontal();
        if (GUILayout.Button("Start / restart shift", GUILayout.Width(170))) game.StartShift();
        if (GUILayout.Button("Pause / resume", GUILayout.Width(130))) game.TogglePause();
        if (GUILayout.Button("Ground", GUILayout.Width(80))) game.HandleCardTap(CardType.Ground);
        if (GUILayout.Button("Heli", GUILayout.Width(80))) game.HandleCardTap(CardType.Helicopter);
        if (GUILayout.Button("Tanker", GUILayout.Width(80))) game.HandleCardTap(CardType.AirTanker);
        GUILayout.EndHorizontal();

        if (driveRadioFromSlider)
        {
            GUILayout.BeginHorizontal();
            GUILayout.Label("Radio knob:", GUILayout.Width(90));
            radioKnob = GUILayout.HorizontalSlider(radioKnob, 0f, 1f, GUILayout.Width(400));
            GUILayout.EndHorizontal();
        }

        GUILayout.EndArea();
    }
}