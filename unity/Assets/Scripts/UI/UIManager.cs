// UIManager.cs — Ahmad (design doc, sections 7, 9 and 14).
//
// The HUD and the screens. Read-only: it shows what GameManager, RadioTuning, Dispatch and
// PanoramaView report, and its buttons only call GameManager's public methods.
//
// HUD:     forest meter, shift timer, radio readout (current frequency + the sector in view),
//          crew cooldown overlays, short messages ("No fire on this channel").
// Screens: pause, disconnected / reconnected (with Resume), end (with Restart), optional menu.
//
// Every UI field is optional: leave one empty and that part is simply skipped, so the UI can be
// built (and restyled) piece by piece. Buttons are hooked up here in code, not in the Inspector.

using TMPro;
using UnityEngine;
using UnityEngine.UI;

public class UIManager : MonoBehaviour
{
    [Header("Game")]
    [SerializeField] private GameManager game;
    [SerializeField] private RadioTuning radio;
    [SerializeField] private Dispatch dispatch;
    [SerializeField] private PanoramaView panorama;

    [Header("HUD")]
    [Tooltip("Parent of the whole HUD. Shown only while the game is Running. Must not hold this UIManager.")]
    [SerializeField] private GameObject hudRoot;
    [Tooltip("Image with Image Type = Filled. Shows forest health 0..1.")]
    [SerializeField] private Image meterFill;
    [SerializeField] private TMP_Text meterText;          // "Forest 87%"
    [Tooltip("Meter colour by value: left = 0% (red), right = 100% (olive).")]
    [SerializeField] private Gradient meterColour;
    [SerializeField] private TMP_Text timerText;          // "3:42"
    [SerializeField] private TMP_Text radioText;          // value only: "153.42 MHz" (the "RADIO" label is static text)
    [SerializeField] private TMP_Text sectorText;         // label: "SECTOR 5" (shown 1..10)
    [SerializeField] private TMP_Text sectorFreqText;     // value: "154.50  [TUNED]"
    [Tooltip("Filled images over the crew icons, in order: Ground, Helicopter, Air tanker. 1 = just used, 0 = ready.")]
    [SerializeField] private Image[] cooldownOverlays = new Image[3];
    [Tooltip("The name under each card: Ground, Helicopter, Air tanker. Shows the destination while travelling.")]
    [SerializeField] private TMP_Text[] crewNameTexts = new TMP_Text[3];
    [SerializeField] private TMP_Text messageText;
    [SerializeField] private float messageSeconds = 2.5f;

    [Header("Screens")]
    [SerializeField] private GameObject pausePanel;
    [SerializeField] private GameObject disconnectPanel;
    [SerializeField] private TMP_Text disconnectText;
    [SerializeField] private GameObject endPanel;
    [SerializeField] private TMP_Text endText;
    [SerializeField] private GameObject menuPanel;        // optional: only if GameManager's autoStart is off

    private static readonly CardType[] Crews = { CardType.Ground, CardType.Helicopter, CardType.AirTanker };
    private static readonly string[] CrewNames = { "Ground Crew", "Helicopter", "Air Tanker" };

    private float messageTimeLeft;
    private bool pausedByDisconnect;   // true from a disconnect until the game leaves Paused

    // =====================================================================
    // Setup
    // =====================================================================

    private void Awake()
    {
        if (game == null || radio == null || dispatch == null || panorama == null)
            Debug.LogError("UIManager: assign GameManager, RadioTuning, Dispatch and PanoramaView.", this);

        if (messageText != null) messageText.text = "";
    }

    private void OnEnable()
    {
        if (dispatch != null) dispatch.OnDenied += ShowDenied;
    }

    private void OnDisable()
    {
        if (dispatch != null) dispatch.OnDenied -= ShowDenied;
    }

    // =====================================================================
    // Every frame: copy the game's state onto the UI
    // =====================================================================

    private void Update()
    {
        if (game == null || radio == null || dispatch == null || panorama == null) return;

        UpdateHud();
        UpdateMessage();
        UpdateScreens();
    }

    private void UpdateHud()
    {
        if (meterFill != null)
        {
            meterFill.fillAmount = game.Meter01;
            if (meterColour != null) meterFill.color = meterColour.Evaluate(game.Meter01);
        }
        if (meterText != null) meterText.text = $"{Mathf.CeilToInt(game.Meter01 * 100f)}%";

        if (timerText != null)
        {
            int s = Mathf.CeilToInt(game.TimeRemaining);
            timerText.text = $"{s / 60}:{s % 60:00}";
        }

        if (radioText != null) radioText.text = $"{radio.CurrentFrequency:0.00} MHz";

        int sector = panorama.CurrentSector;
        bool locked = radio.TunedSector == sector;        // tuned to the sector you are looking at
        if (sectorText != null) sectorText.text = $"SECTOR {sector + 1}";
        if (sectorFreqText != null)
            sectorFreqText.text = $"{radio.FrequencyOf(sector):0.00} MHz" + (locked ? "  [TUNED]" : "");

        for (int i = 0; i < cooldownOverlays.Length && i < Crews.Length; i++)
        {
            if (cooldownOverlays[i] != null)
                cooldownOverlays[i].fillAmount = dispatch.GetCooldown01(Crews[i]);
        }


        // Under each card: its name, or where its crew is going and how long until it arrives.
        for (int i = 0; i < crewNameTexts.Length && i < Crews.Length; i++)
        {
            if (crewNameTexts[i] == null) continue;
            crewNameTexts[i].text = dispatch.TryGetCrewForCard(Crews[i], out int target, out float secondsLeft)
                ? $"S{target + 1} → {Mathf.CeilToInt(secondsLeft)}s"
                : CrewNames[i];
        }
    }

    // =====================================================================
    // Messages
    // =====================================================================

    private void ShowDenied(DenyReason reason)
    {
        switch (reason)
        {
            case DenyReason.NotTuned: ShowMessage("Tune the radio to a fire first"); break;
            case DenyReason.NoFire: ShowMessage("No fire on this channel"); break;
            case DenyReason.CrewEnRoute: ShowMessage("A crew is already on the way"); break;
            case DenyReason.OnCooldown: ShowMessage("That crew isn't ready yet"); break;
        }
    }

    public void ShowMessage(string text)
    {
        if (messageText == null) return;
        messageText.text = text;
        messageTimeLeft = messageSeconds;
    }

    private void UpdateMessage()
    {
        if (messageText == null || messageTimeLeft <= 0f) return;
        messageTimeLeft -= Time.unscaledDeltaTime;   // unscaled: keeps counting if timeScale is ever 0
        if (messageTimeLeft <= 0f) messageText.text = "";
    }

    // =====================================================================
    // Screens
    // =====================================================================

    private void UpdateScreens()
    {
        GameState state = game.State;

        // Remember that this pause came from a disconnect, so the reconnect screen stays up
        // (showing "Reconnected") until the player resumes.
        if (!game.Connected && state == GameState.Paused) pausedByDisconnect = true;
        if (state != GameState.Paused) pausedByDisconnect = false;

        SetActive(hudRoot, state == GameState.Running);
        SetActive(menuPanel, state == GameState.Menu);
        SetActive(endPanel, state == GameState.Ended);
        SetActive(disconnectPanel, state == GameState.Paused && pausedByDisconnect);
        SetActive(pausePanel, state == GameState.Paused && !pausedByDisconnect);

        if (state == GameState.Paused && pausedByDisconnect)
        {
            if (disconnectText != null)
                disconnectText.text = game.Connected
                    ? "Reconnected.\nPress BUTTON to continue."
                    : "Controller disconnected.\nReconnecting...";
        }

        if (state == GameState.Ended && endText != null)
            endText.text = game.Won
                ? "Dawn breaks.\nThe forest made it through the night.\n\nPress BUTTON to start a new shift."
                : "The forest is lost.\n\nPress BUTTON to start a new shift.";
    }

    private static void SetActive(GameObject go, bool on)
    {
        if (go != null && go.activeSelf != on) go.SetActive(on);
    }
}