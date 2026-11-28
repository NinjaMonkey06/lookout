// ControllerBridge.cs
// Owner: Saad. The only place where the game rules and Ahmad's ControllerLink
// meet. Everything else (GameManager, FireSystem, ...) knows nothing about
// the controller.
//
// Controller to game:
//   Radio01        -> RadioTuning.UpdateTuning (every frame)
//   OnCardTapped   -> GameManager.HandleCardTap
//   OnPausePressed -> GameManager.TogglePause
//   Connected      -> GameManager.SetConnected (keyboard fallback counts as connected)
//
// Game to controller (set every frame, ControllerLink sends them at 20 Hz):
//   Wind, Strength (fire in PanoramaView.CurrentSector), Static01, Alarm, State
//   and every Dispatch cue -> ControllerLink.PlayCue
//
// Written against the ControllerLink API in section 7 of the design doc.
// If a name differs in Ahmad's version, fix it here and nowhere else.

using UnityEngine;

public class ControllerBridge : MonoBehaviour
{
    [SerializeField] private ControllerLink link;
    [SerializeField] private PanoramaView panorama;
    [SerializeField] private GameManager game;
    [SerializeField] private WindSystem wind;
    [SerializeField] private FireSystem fire;
    [SerializeField] private RadioTuning radio;
    [SerializeField] private Dispatch dispatch;

    private void OnEnable()
    {
        link.OnCardTapped += game.HandleCardTap;
        link.OnPausePressed += game.TogglePause;
        dispatch.OnCue += link.PlayCue;
    }

    private void OnDisable()
    {
        if (link != null)
        {
            if (game != null)
            {
                link.OnCardTapped -= game.HandleCardTap;
                link.OnPausePressed -= game.TogglePause;
            }
            if (dispatch != null) dispatch.OnCue -= link.PlayCue;
        }
    }

    private void Update()
    {
        //Controller to game.
        radio.UpdateTuning(link.Radio01);
        game.SetConnected(link.UseKeyboard || link.Connected);

        //Game to controller.
        link.Wind = wind.Wind;
        link.Strength = fire.GetStrength(panorama.CurrentSector);
        link.Static01 = radio.Static01;
        link.Alarm = game.Alarm;
        link.State = game.State;
    }
}