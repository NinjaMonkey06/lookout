// DevTicker.cs
// TEMPORARY test driver. It plays the role GameManager will have later:
// it runs the shift clock and ticks the game systems. Delete it once
// GameManager exists.
//
// Use "speed" to fast-forward (10 = ten times faster) so you can watch
// a whole shift in half a minute. Set it to 1 when testing Dispatch, so
// crew travel times (3 to 4 s) run at real speed.

using System.Text;
using UnityEngine;

public class DevTicker : MonoBehaviour
{
    [SerializeField] private GameConfig config;
    [SerializeField] private WindSystem wind;
    [SerializeField] private FireSystem fire;
    [SerializeField] private RadioTuning radio;   // optional
    [SerializeField] private Dispatch dispatch;   // optional, needs radio
    [SerializeField, Range(1f, 50f)] private float speed = 10f;

    private float elapsed;
    private float radioKnob = 0.05f; // stands in for ControllerLink.Radio01

    private void Start()
    {
        wind.OnWindShift += OnWindShift;
        fire.OnFireStarted += OnFireStarted;
        fire.OnFireChanged += OnFireChanged;
        fire.OnFireOut += OnFireOut;
        if (dispatch != null)
        {
            dispatch.OnCue += OnCue;
            dispatch.OnDenied += OnDenied;
        }

        StartShift();
    }

    private void OnDestroy()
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
    }

    private void StartShift()
    {
        elapsed = 0f;
        wind.StartShift();
        fire.StartShift();
        if (dispatch != null) dispatch.StartShift();
    }

    private void Update()
    {
        float dt = Time.deltaTime * speed;
        elapsed += dt;
        float p = config.Progress01(elapsed);

        wind.Tick(dt, p);   // wind first, so fire sees the current wind
        fire.Tick(dt, p);

        if (radio != null) radio.UpdateTuning(radioKnob);
        if (dispatch != null) dispatch.Tick(dt);
    }

    private void OnWindShift() =>
        Debug.Log($"[{elapsed:F0}s] WIND -> {wind.Wind:F2} (direction {wind.Direction})");

    private void OnFireStarted(int s) =>
        Debug.Log($"[{elapsed:F0}s] FIRE STARTED in sector {s}, strength {fire.GetStrength(s)}");

    private void OnFireChanged(int s, int strength) =>
        Debug.Log($"[{elapsed:F0}s] FIRE CHANGED in sector {s}, strength now {strength}");

    private void OnFireOut(int s) =>
        Debug.Log($"[{elapsed:F0}s] FIRE OUT in sector {s}");

    private void OnCue(Cue cue) =>
        Debug.Log($"[{elapsed:F0}s] CUE -> {cue}");

    private void OnDenied(DenyReason reason) =>
        Debug.Log($"[{elapsed:F0}s] DENIED: {reason}");

    private void OnGUI()
    {
        var sb = new StringBuilder();
        for (int i = 0; i < fire.SectorCount; i++)
        {
            int st = fire.GetStrength(i);
            sb.Append($"[{i}:{(st == 0 ? "-" : st.ToString())}] ");
        }
        GUI.Label(new Rect(10, 10, 900, 24),
            $"t = {elapsed:F0}s / {config.shiftLength:F0}s   wind = {wind.Wind:F2}   drain = {fire.TotalDrainPerSecond:F2}/s");
        GUI.Label(new Rect(10, 34, 900, 24), sb.ToString());

        // Buttons instead of key presses, so this works whichever Input
        // system the project uses.
        if (GUI.Button(new Rect(10, 62, 200, 28), "Restart shift"))
            StartShift();
        if (GUI.Button(new Rect(220, 62, 260, 28), "Put out first burning sector"))
        {
            for (int i = 0; i < fire.SectorCount; i++)
                if (fire.Extinguish(i)) break;
        }

        if (radio != null)
        {
            GUI.Label(new Rect(10, 100, 120, 24), "Radio knob:");
            radioKnob = GUI.HorizontalSlider(new Rect(100, 106, 400, 20), radioKnob, 0f, 1f);
            if (GUI.Button(new Rect(520, 98, 260, 28), "Tune to first burning sector"))
            {
                for (int i = 0; i < fire.SectorCount; i++)
                {
                    if (fire.IsBurning(i))
                    {
                        radioKnob = (i + 0.5f) / fire.SectorCount;
                        break;
                    }
                }
            }
            GUI.Label(new Rect(10, 124, 900, 24),
                $"RADIO {radio.CurrentFrequency:F2} MHz   tuned sector = {radio.TunedSector}   static = {radio.Static01:F2}");
        }

        if (dispatch != null)
        {
            GUI.Label(new Rect(10, 152, 120, 24), "Tap a card:");
            if (GUI.Button(new Rect(100, 148, 150, 28), "Ground crew"))
                dispatch.HandleCardTap(CardType.Ground);
            if (GUI.Button(new Rect(260, 148, 150, 28), "Helicopter"))
                dispatch.HandleCardTap(CardType.Helicopter);
            if (GUI.Button(new Rect(420, 148, 150, 28), "Air tanker"))
                dispatch.HandleCardTap(CardType.AirTanker);
            if (GUI.Button(new Rect(580, 148, 150, 28), "Unknown (255)"))
                dispatch.HandleCardTap(CardType.Unknown);

            GUI.Label(new Rect(10, 180, 900, 24),
                $"Cooldowns:  ground {dispatch.GetCooldownRemaining(CardType.Ground):F1}s   " +
                $"heli {dispatch.GetCooldownRemaining(CardType.Helicopter):F1}s   " +
                $"tanker {dispatch.GetCooldownRemaining(CardType.AirTanker):F1}s");
        }
    }
}