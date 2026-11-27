// LookoutTypes.cs — shared enums (design doc, section 7).
// The numbers match the packet fields in section 5 (card_type, cue_id, game_state),
// so ControllerLink can cast bytes straight to these enums. Do not renumber.

public enum CardType  { None = 0, Ground = 1, Helicopter = 2, AirTanker = 3, Unknown = 255 }
public enum Cue       { None = 0, CrewSent = 1, Denied = 2, FireOut = 3, CrewFailed = 4 }
public enum GameState { Menu = 0, Running = 1, Paused = 2, Ended = 3 }
