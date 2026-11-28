// RadioTuning.cs
// Owner: Saad. Turns the radio knob position into: which sector's channel
// you are tuned to, how much static you hear, and the frequency readout.
//
// The calibrated radio range (0..1000, see GameConfig) is split into one
// channel per sector. Sector i's channel is centred at (i + 0.5) channel
// widths. With the starting numbers that is 50, 150, ... 950, and the
// frequencies 150.5, 151.5, ... 159.5 MHz.
//
//  - TunedSector: the sector whose channel you are inside, or -1.
//    You are inside when you are within "tunedWindow" of its centre.
//  - Static01: 0 = perfectly on a channel centre, 1 = pure static.
//    min(1, distance from nearest centre / staticFalloff).
//
// This class has no input of its own. Whoever owns the ControllerLink
// calls UpdateTuning(link.Radio01) every frame (GameManager will do it).

using UnityEngine;

public class RadioTuning : MonoBehaviour
{
    [SerializeField] private GameConfig config;

    //Sector whose channel is tuned in, or -1 if none.
    public int TunedSector { get; private set; } = -1;

    //0 = perfectly tuned, 1 = pure static. Sent to the controller's RADIO buzzer.
    public float Static01 { get; private set; } = 1f;

    //Where the knob points right now, in MHz.
    public float CurrentFrequency { get; private set; }

    private void Awake()
    {
        if (config == null)
            Debug.LogError("RadioTuning: assign the GameConfig asset in the Inspector.", this);
        CurrentFrequency = config != null ? config.frequencyMin : 0f;
    }

    //Centre frequency of a sector's channel in MHz (sector 0 = 150.5, sector 9 = 159.5).
    public float FrequencyOf(int sector)
    {
        float channelMHz = (config.frequencyMax - config.frequencyMin) / config.sectorCount;
        return config.frequencyMin + (sector + 0.5f) * channelMHz;
    }

    //Call every frame with the radio knob value 0..1.
    public void UpdateTuning(float radio01)
    {
        radio01 = Mathf.Clamp01(radio01);

        float units = radio01 * config.radioRange;
        float channelWidth = config.radioRange / config.sectorCount;

        // Channels are evenly spaced, so the nearest centre belongs to the
        // channel whose slice the knob is in.
        int nearest = Mathf.Clamp(Mathf.FloorToInt(units / channelWidth), 0, config.sectorCount - 1);
        float centre = (nearest + 0.5f) * channelWidth;
        float distance = Mathf.Abs(units - centre);

        // Silent anywhere inside the tuned window; from its edge, static rises to 1 at staticFalloff
        // (50 = midway between two channels).
        float ramp = config.staticFalloff - config.tunedWindow;
        Static01 = ramp <= 0f ? (distance <= config.tunedWindow ? 0f : 1f)
                              : Mathf.Clamp01((distance - config.tunedWindow) / ramp);
        
        TunedSector = distance <= config.tunedWindow ? nearest : -1;
        CurrentFrequency = config.frequencyMin + radio01 * (config.frequencyMax - config.frequencyMin);
    }
}