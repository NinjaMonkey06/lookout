// Dispatch.cs
// Owner: Saad. Crew cards: taps, cooldowns, crews in transit, outcomes.
//
// Rules (design doc section 2, plus the decisions agreed with Ahmad):
//  On a card tap:
//   - Unknown card (None / 255): ignored, no sound, no message.
//   - Denied (denied sound, no cooldown used) if, checked in this order:
//       NotTuned     the radio is not tuned to any channel
//       NoFire       the tuned sector has no fire
//       CrewEnRoute  a crew is already travelling to that sector
//       OnCooldown   that card is still cooling down
//   - Otherwise: crew sent. The fire's strength is LOCKED at the tap and
//     success or failure is decided right then (crew.maxStrength >= strength).
//     The card goes on cooldown and the Crew sent sound plays.
//  When the crew arrives (after its travel time):
//   - Success: the fire is put out completely, even if it merged up while
//     the crew was travelling. Fire out sound.
//   - Failure: the fire keeps burning. Crew failed sound.
//   - If the fire is already gone: nothing happens, no sound (fallback only).
//  During travel the fire keeps draining the meter and can still spread.
//
// Like the other systems this has no clock of its own: GameManager calls
// StartShift() and Tick(dt) while Running, and calls HandleCardTap() from
// ControllerLink.OnCardTapped.

using System;
using System.Collections.Generic;
using UnityEngine;

public enum DenyReason
{
    NotTuned,     // UI: "Tune the radio to a fire first"
    NoFire,       // UI: "No fire on this channel"
    CrewEnRoute,  // UI: "A crew is already on the way"
    OnCooldown    // UI: the card's cooldown indicator already shows this
}

public class Dispatch : MonoBehaviour
{
    [SerializeField] private GameConfig config;
    [SerializeField] private FireSystem fire;
    [SerializeField] private RadioTuning radio;

    private class Crew
    {
        public int sector;
        public CardType card;    // which card sent it (for the HUD)
        public bool success;     // decided at the tap
        public float timeLeft;   // seconds until arrival
    }

    private readonly List<Crew> crewsInTransit = new List<Crew>();
    private readonly float[] cooldownRemaining = new float[GameConfig.CrewTypes];

    //A controller cue to play: CrewSent, Denied, FireOut or CrewFailed.
    //GameManager forwards this to ControllerLink.PlayCue.
    public event Action<Cue> OnCue;

    //A tap was denied, and why. Ahmad's UIManager shows the message.
    //OnCue(Cue.Denied) is raised too, so the sound is not his job.
    public event Action<DenyReason> OnDenied;

    private void Awake()
    {
        if (config == null || fire == null || radio == null)
            Debug.LogError("Dispatch: assign GameConfig, FireSystem and RadioTuning in the Inspector.", this);
    }

    

    //Seconds left on a card's cooldown, 0 when ready.
    public float GetCooldownRemaining(CardType card)
    {
        int i = (int)card - 1;
        return (i >= 0 && i < cooldownRemaining.Length) ? cooldownRemaining[i] : 0f;
    }

    //1 = just used, 0 = ready. Use for the cooldown overlay on a crew icon.
    public float GetCooldown01(CardType card)
    {
        if (!config.TryGetCrew(card, out CrewDef crew) || crew.cooldown <= 0f) return 0f;
        return Mathf.Clamp01(GetCooldownRemaining(card) / crew.cooldown);
    }

    public bool IsReady(CardType card) => GetCooldownRemaining(card) <= 0f;

    public bool IsCrewEnRoute(int sector)
    {
        for (int i = 0; i < crewsInTransit.Count; i++)
            if (crewsInTransit[i].sector == sector) return true;
        return false;
    }

    //HUD: the crew travelling to this sector, if any. Read-only.
    public bool TryGetCrewInTransit(int sector, out CardType card, out float secondsLeft)
    {
        for (int i = 0; i < crewsInTransit.Count; i++)
        {
            if (crewsInTransit[i].sector != sector) continue;
            card = crewsInTransit[i].card;
            secondsLeft = crewsInTransit[i].timeLeft;
            return true;
        }
        card = CardType.None;
        secondsLeft = 0f;
        return false;
    }

    //HUD: where this card's crew is going, if it is travelling. Read-only.
    public bool TryGetCrewForCard(CardType card, out int sector, out float secondsLeft)
    {
        for (int i = 0; i < crewsInTransit.Count; i++)
        {
            if (crewsInTransit[i].card != card) continue;
            sector = crewsInTransit[i].sector;
            secondsLeft = crewsInTransit[i].timeLeft;
            return true;
        }
        sector = -1;
        secondsLeft = 0f;
        return false;
    }



    //Call once when a shift begins. Clears cooldowns and crews in flight.
    public void StartShift()
    {
        crewsInTransit.Clear();
        for (int i = 0; i < cooldownRemaining.Length; i++)
            cooldownRemaining[i] = 0f;
    }

    //Call every frame while Running.
    public void Tick(float dt)
    {
        for (int i = 0; i < cooldownRemaining.Length; i++)
            cooldownRemaining[i] = Mathf.Max(0f, cooldownRemaining[i] - dt);

        //Backwards, so crews can be removed as they arrive.
        for (int i = crewsInTransit.Count - 1; i >= 0; i--)
        {
            Crew crew = crewsInTransit[i];
            crew.timeLeft -= dt;
            if (crew.timeLeft > 0f) continue;

            crewsInTransit.RemoveAt(i);
            Arrive(crew);
        }
    }

    //Call when the player taps a card (ControllerLink.OnCardTapped).
    public void HandleCardTap(CardType card)
    {
        //None and Unknown are ignored completely.
        if (!config.TryGetCrew(card, out CrewDef def)) return;

        int sector = radio.TunedSector;
        if (sector < 0) { Deny(DenyReason.NotTuned); return; }

        int strength = fire.GetStrength(sector);
        if (strength <= 0) { Deny(DenyReason.NoFire); return; }

        if (IsCrewEnRoute(sector)) { Deny(DenyReason.CrewEnRoute); return; }
        if (!IsReady(card)) { Deny(DenyReason.OnCooldown); return; }

        //Valid dispatch. Strength is locked now; the outcome is decided now.
        cooldownRemaining[(int)card - 1] = def.cooldown;
        crewsInTransit.Add(new Crew
        {
            sector = sector,
            card = card,
            success = def.maxStrength >= strength,
            timeLeft = def.travelTime
        });
        OnCue?.Invoke(Cue.CrewSent);
    }

    

    private void Deny(DenyReason reason)
    {
        OnDenied?.Invoke(reason);
        OnCue?.Invoke(Cue.Denied);
    }

    private void Arrive(Crew crew)
    {
        if (crew.success)
        {
            //Put the fire out completely, even if it merged up in the meantime.
            //Extinguish returns false if the fire is already gone: then do nothing.
            if (fire.Extinguish(crew.sector))
                OnCue?.Invoke(Cue.FireOut);
        }
        else if (fire.IsBurning(crew.sector))
        {
            OnCue?.Invoke(Cue.CrewFailed);
        }
    }
}