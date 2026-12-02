// ControllerLink.cs — Ahmad (design doc, sections 4, 5 and 7).
//
// The ONLY class that knows about UDP. It turns controller packets into clean values and
// events for the game, and sends the game's output values back to the controller at 20 Hz.
//
// Threads:
//   - A background thread blocks on UdpClient.Receive. It validates each packet, does the
//     sequence check and stores the newest good packet under a lock. It never touches Unity APIs.
//   - The main thread (Update) takes the newest packet, updates Pan01/Zoom01/Radio01, raises
//     events, checks the 500 ms heartbeat and sends output packets. So game code never runs
//     on the network thread.
//
// Keyboard fallback (UseKeyboard = true): A/D = pan, W/S = zoom, Q/E = radio,
// 1/2/3 = cards, Esc = pause. Connected is always true in this mode and nothing is sent.

using System;
using System.Diagnostics;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Threading;
using UnityEngine;
#if ENABLE_INPUT_SYSTEM
using UnityEngine.InputSystem;
#endif
using Debug = UnityEngine.Debug;

public class ControllerLink : MonoBehaviour
{
    // ---------- Constants from the design doc ----------
    const int GamePort = 4210;              // Unity listens here
    const int ControllerPort = 4211;        // ESP32 listens here
    const int ControllerPacketLength = 22;  // type 1
    const int GamePacketLength = 19;        // type 2
    const byte TypeControllerToGame = 1;
    const byte TypeGameToController = 2;
    const byte ProtocolVersion = 1;
    const double HeartbeatTimeoutSeconds = 0.5;
    const float SendIntervalSeconds = 1f / 20f;   // 20 Hz

    // ---------- Inputs (read by game code on the main thread) ----------
    public float Pan01   { get; private set; }   // 0–1
    public float Zoom01  { get; private set; }
    public float Radio01 { get; private set; }
    public bool  Connected { get; private set; }
    public event Action<CardType> OnCardTapped;   // one call per tap
    public event Action OnPausePressed;
    public event Action<bool> OnConnectionChanged;

    // ---------- Outputs (set by game systems; sent at 20 Hz) ----------
    float wind;          // −1..1
    int strength;        // 0–5
    float static01;      // 0 tuned .. 1 pure static
    bool alarm;
    GameState state;
    byte cueCount;       // +1 per PlayCue, wraps at 255
    Cue cueId;

    public float Wind      { set { wind = Mathf.Clamp(value, -1f, 1f); } }
    public int   Strength  { set { strength = Mathf.Clamp(value, 0, 5); } }
    public float Static01  { set { static01 = Mathf.Clamp01(value); } }
    public bool  Alarm     { set { alarm = value; } }
    public GameState State { set { state = value; } }

    public void PlayCue(Cue cue)
    {
        if (cue == Cue.None) return;
        cueCount++;          // byte arithmetic wraps 255 -> 0, like the doc says
        cueId = cue;
    }

    [Tooltip("Fallback mode: drive inputs from keyboard instead of the controller.")]
    public bool UseKeyboard;
    const int InputDeadband = 30;

    [Header("Debug")]
    public bool ShowDebugPanel = true;
    [Tooltip("Test plan #3: randomly drop this % of received packets.")]
    [Range(0, 100)] public int DebugDropPercent = 0;

    // ---------- Network state shared with the receive thread (guarded by 'gate') ----------
    readonly object gate = new object();
    readonly Stopwatch clock = Stopwatch.StartNew();   // thread-safe time source
    UdpClient udp;
    Thread receiveThread;
    volatile bool running;

    byte[] newestPacket;          // newest valid packet not yet read by Update
    bool newestAfterGap;          // a 500 ms gap happened before it: Update must re-baseline
    IPEndPoint controllerEndPoint; // where to send: sender's IP, port 4211
    double lastValidReceiveTime = -1;
    bool haveSequence;            // false until the first packet after (re)connect
    uint lastSequence;
    uint receivedCount, lostCount, staleCount, debugDroppedCount;

    // ---------- Main-thread-only state ----------
    uint sendSequence;
    uint sentCount;
    uint lastControllerTimeMs;    // t_ms of the newest packet, echoed back for RTT
    byte lastPauseCount, lastCardCount;
    CardType lastCard = CardType.None;
    byte lastStatus;
    float sendTimer;
    System.Random dropRandom;     // used only on the receive thread

    // =====================================================================
    // Lifecycle
    // =====================================================================

    void OnEnable()
    {
        // Keep running (and answering the controller) when another window has focus, e.g. the
        // terminal running fake_controller.py. Without this the Editor pauses Update when unfocused.
        Application.runInBackground = true;

        dropRandom = new System.Random();
        try
        {
            udp = new UdpClient(new IPEndPoint(IPAddress.Any, GamePort));
            udp.Client.ReceiveTimeout = 100;   // ms; lets the thread notice 'running = false'
        }
        catch (SocketException e)
        {
            Debug.LogError($"ControllerLink: could not open UDP port {GamePort} ({e.Message}). " +
                           "Is another Unity instance or the fake controller test using it?");
            udp = null;
            return;
        }

        running = true;
        receiveThread = new Thread(ReceiveLoop) { IsBackground = true, Name = "ControllerLink RX" };
        receiveThread.Start();
        Debug.Log($"ControllerLink: listening on UDP {GamePort}");
    }

    void OnDisable()
    {
        running = false;
        udp?.Close();                 // makes a blocked Receive() throw, so the thread exits
        receiveThread?.Join(500);
        udp = null;
        receiveThread = null;
    }

    void Update()
    {
        // K switches between the controller and the keyboard at any time (e.g. playing a build without hardware).
        if (PressedToggle()) UseKeyboard = !UseKeyboard;

        if (UseKeyboard)
        {
            UpdateFromKeyboard();
            SetConnected(true);
        }
        else
        {
            UpdateFromNetwork();
        }

        // 20 Hz send accumulator. Unscaled time, because the game may set timeScale = 0 when paused.
        sendTimer += Time.unscaledDeltaTime;
        if (sendTimer >= SendIntervalSeconds)
        {
            sendTimer -= SendIntervalSeconds;
            if (sendTimer > SendIntervalSeconds) sendTimer = 0f;   // after a long frame, don't burst
            SendGamePacket();
        }
    }

    // =====================================================================
    // Receive thread: validate, sequence check, store newest packet
    // =====================================================================

    void ReceiveLoop()
    {
        var from = new IPEndPoint(IPAddress.Any, 0);
        while (running)
        {
            byte[] data;
            try
            {
                data = udp.Receive(ref from);
            }
            catch (SocketException)
            {
                // Timeout (normal, every 100 ms with no data) or Windows "connection reset"
                // after sending to a controller that went away. Either way: keep listening.
                continue;
            }
            catch (ObjectDisposedException)
            {
                break;   // socket closed in OnDisable
            }

            HandleDatagram(data, from);
        }
    }

    void HandleDatagram(byte[] data, IPEndPoint from)
    {
        // Test plan #3: pretend some packets were lost on the way.
        if (DebugDropPercent > 0 && dropRandom.Next(100) < DebugDropPercent)
        {
            lock (gate) debugDroppedCount++;
            return;
        }

        // Drop anything with the wrong length, magic, type or version (section 5).
        if (data.Length != ControllerPacketLength) return;
        if (data[0] != (byte)'L' || data[1] != (byte)'K') return;
        if (data[2] != TypeControllerToGame || data[3] != ProtocolVersion) return;

        uint seq = BitConverter.ToUInt32(data, 4);   // little-endian on every PC Unity runs on

        lock (gate)
        {
            // Section 5: after any heartbeat timeout (500 ms with no valid packet), this packet is
            // the new baseline. Checked here, on the receive thread, so it works even if Update
            // did not run during the gap. Otherwise a rebooted ESP32 (seq back at 0) is dropped.
            double now = clock.Elapsed.TotalSeconds;
            bool afterGap = lastValidReceiveTime < 0 || now - lastValidReceiveTime > HeartbeatTimeoutSeconds;
            if (afterGap) haveSequence = false;

            if (haveSequence)
            {
                // (int)(seq - last) > 0 means "newer", even across the 2^32 wrap-around.
                int diff = unchecked((int)(seq - lastSequence));
                if (diff <= 0)
                {
                    staleCount++;   // duplicate or arrived out of order: drop it
                    return;
                }
                lostCount += (uint)(diff - 1);   // every skipped number is a lost packet
            }
            haveSequence = true;
            lastSequence = seq;

            newestPacket = data;
            newestAfterGap |= afterGap;   // |= : keep the flag even if a newer packet replaces this one
            controllerEndPoint = new IPEndPoint(from.Address, ControllerPort);
            lastValidReceiveTime = now;
            receivedCount++;
        }
    }

    // =====================================================================
    // Main thread: apply the newest packet, raise events, heartbeat
    // =====================================================================

    void UpdateFromNetwork()
    {
        byte[] packet;
        bool afterGap;
        double secondsSinceLastPacket;
        lock (gate)
        {
            packet = newestPacket;
            newestPacket = null;
            afterGap = newestAfterGap;
            newestAfterGap = false;
            secondsSinceLastPacket = lastValidReceiveTime < 0
                ? double.MaxValue
                : clock.Elapsed.TotalSeconds - lastValidReceiveTime;
        }

        if (packet != null)
        {
            ApplyControllerPacket(packet, afterGap);
        }
        else if (Connected && secondsSinceLastPacket > HeartbeatTimeoutSeconds)
        {
            SetConnected(false);
            // The controller may have rebooted (sequence back to 0), so the next
            // packet starts a fresh sequence baseline instead of looking "stale".
            lock (gate) haveSequence = false;
        }
    }

    void ApplyControllerPacket(byte[] p, bool afterGap)
    {
        // Byte layout from section 5 (offsets in comments).
        uint tMs        = BitConverter.ToUInt32(p, 8);    // 8  t_ms
        ushort pan      = BitConverter.ToUInt16(p, 12);   // 12 pan   0–1000
        ushort zoom     = BitConverter.ToUInt16(p, 14);   // 14 zoom  0–1000
        ushort radio    = BitConverter.ToUInt16(p, 16);   // 16 radio 0–1000
        byte pauseCount = p[18];                          // 18
        byte cardCount  = p[19];                          // 19
        byte cardType   = p[20];                          // 20
        lastStatus      = p[21];                          // 21 bit0 RFID ok, bit1 inputs ok

        lastControllerTimeMs = tMs;
        Pan01 = Deadband(Pan01, pan);
        Zoom01 = Deadband(Zoom01, zoom);
        Radio01 = Deadband(Radio01, radio);
        lastCard = ToCardType(cardType);

        if (!Connected || afterGap)
        {
            // First packet after (re)connect or any 500 ms gap: take the counters as the
            // baseline, fire no events (a rebooted controller restarts its counters at 0).
            lastPauseCount = pauseCount;
            lastCardCount = cardCount;
            SetConnected(true);
            return;
        }

        // A press happened if the counter changed. Byte subtraction handles the 255 -> 0 wrap.
        // If two presses arrived between frames, fire twice (pause, unpause).
        byte presses = unchecked((byte)(pauseCount - lastPauseCount));
        lastPauseCount = pauseCount;
        for (int i = 0; i < presses; i++) OnPausePressed?.Invoke();

        // Card taps: we only know the type of the LATEST tap, so fire once per change.
        if (cardCount != lastCardCount)
        {
            lastCardCount = cardCount;
            OnCardTapped?.Invoke(lastCard);   // Dispatch ignores CardType.Unknown
        }
    }

    // Pot noise filter: ignore changes smaller than InputDeadband (in 0..1000 units), so a knob
    // that is not being touched holds still. The ends (0 and 1000) are always reached exactly.
    static float Deadband(float current01, ushort raw)
    {
        float next = Mathf.Clamp01(raw / 1000f);
        if (next <= 0f || next >= 1f) return next;
        return Mathf.Abs(next - current01) * 1000f >= InputDeadband ? next : current01;
    }

    static CardType ToCardType(byte b)
    {
        switch (b)
        {
            case 0: return CardType.None;
            case 1: return CardType.Ground;
            case 2: return CardType.Helicopter;
            case 3: return CardType.AirTanker;
            default: return CardType.Unknown;   // 255, or anything we don't recognise
        }
    }

    void SetConnected(bool value)
    {
        if (value == Connected) return;
        Connected = value;
        Debug.Log(value ? "ControllerLink: controller connected" : "ControllerLink: controller disconnected");
        OnConnectionChanged?.Invoke(value);
    }

    // =====================================================================
    // Sending the type-2 packet (19 bytes, 20 Hz)
    // =====================================================================

    void SendGamePacket()
    {
        if (UseKeyboard || udp == null) return;

        IPEndPoint target;
        lock (gate) target = controllerEndPoint;
        if (target == null) return;   // no controller has ever talked to us yet

        var buffer = new byte[GamePacketLength];
        using (var w = new BinaryWriter(new MemoryStream(buffer)))   // BinaryWriter is little-endian
        {
            w.Write((byte)'L');                                       // 0  magic
            w.Write((byte)'K');                                       // 1
            w.Write(TypeGameToController);                            // 2  type
            w.Write(ProtocolVersion);                                 // 3  version
            w.Write(sendSequence++);                                  // 4  seq (u32)
            w.Write(lastControllerTimeMs);                            // 8  echo_t_ms (u32)
            w.Write((sbyte)Mathf.RoundToInt(wind * 100f));            // 12 wind (i8)
            w.Write((byte)strength);                                  // 13 strength
            w.Write((byte)Mathf.RoundToInt(static01 * 100f));         // 14 static_level
            w.Write(cueCount);                                        // 15 cue_count
            w.Write((byte)cueId);                                     // 16 cue_id
            w.Write((byte)(alarm ? 1 : 0));                           // 17 alarm
            w.Write((byte)state);                                     // 18 game_state
        }

        try
        {
            udp.Send(buffer, buffer.Length, target);
            sentCount++;
        }
        catch (SocketException e)
        {
            Debug.LogWarning($"ControllerLink: send failed ({e.Message})");
        }
    }

    // =====================================================================
    // Keyboard fallback
    // =====================================================================

    const float PanSpeed = 0.5f;     // full range in 2 s
    const float ZoomSpeed = 1.0f;    // full range in 1 s
    const float RadioSpeed = 0.1f;   // slow, so you can stop inside a ±0.02 channel window

    void UpdateFromKeyboard()
    {
        float dt = Time.unscaledDeltaTime;

        Pan01   = Mathf.Clamp01(Pan01   + Axis(KeyD(), KeyA()) * PanSpeed * dt);
        Zoom01  = Mathf.Clamp01(Zoom01  + Axis(KeyW(), KeyS()) * ZoomSpeed * dt);
        Radio01 = Mathf.Clamp01(Radio01 + Axis(KeyE(), KeyQ()) * RadioSpeed * dt);

        if (Pressed1()) { lastCard = CardType.Ground;     OnCardTapped?.Invoke(CardType.Ground); }
        if (Pressed2()) { lastCard = CardType.Helicopter; OnCardTapped?.Invoke(CardType.Helicopter); }
        if (Pressed3()) { lastCard = CardType.AirTanker;  OnCardTapped?.Invoke(CardType.AirTanker); }
        if (PressedEsc()) OnPausePressed?.Invoke();
    }

    static float Axis(bool positive, bool negative) => (positive ? 1f : 0f) - (negative ? 1f : 0f);

    // Works with either Unity input system (new projects use the Input System package).
#if ENABLE_INPUT_SYSTEM
    static bool Held(Key k)    => Keyboard.current != null && Keyboard.current[k].isPressed;
    static bool Pressed(Key k) => Keyboard.current != null && Keyboard.current[k].wasPressedThisFrame;
    static bool KeyA() => Held(Key.A);  static bool KeyD() => Held(Key.D);
    static bool KeyW() => Held(Key.W);  static bool KeyS() => Held(Key.S);
    static bool KeyQ() => Held(Key.Q);  static bool KeyE() => Held(Key.E);
    static bool Pressed1()   => Pressed(Key.Digit1);
    static bool Pressed2()   => Pressed(Key.Digit2);
    static bool Pressed3()   => Pressed(Key.Digit3);
    static bool PressedEsc() => Pressed(Key.Escape);
    static bool PressedToggle() => Pressed(Key.K);

#else
    static bool KeyA() => Input.GetKey(KeyCode.A);  static bool KeyD() => Input.GetKey(KeyCode.D);
    static bool KeyW() => Input.GetKey(KeyCode.W);  static bool KeyS() => Input.GetKey(KeyCode.S);
    static bool KeyQ() => Input.GetKey(KeyCode.Q);  static bool KeyE() => Input.GetKey(KeyCode.E);
    static bool Pressed1()   => Input.GetKeyDown(KeyCode.Alpha1);
    static bool Pressed2()   => Input.GetKeyDown(KeyCode.Alpha2);
    static bool Pressed3()   => Input.GetKeyDown(KeyCode.Alpha3);
    static bool PressedEsc() => Input.GetKeyDown(KeyCode.Escape);
    static bool PressedToggle() => Input.GetKeyDown(KeyCode.K);
#endif

    // =====================================================================
    // On-screen debug panel
    // =====================================================================

    void OnGUI()
    {
        if (!ShowDebugPanel) return;

        uint rx, lost, stale, dropped;
        string peer;
        lock (gate)
        {
            rx = receivedCount; lost = lostCount; stale = staleCount; dropped = debugDroppedCount;
            peer = controllerEndPoint != null ? controllerEndPoint.Address.ToString() : "none";
        }

        GUILayout.BeginArea(new Rect(10, 10, 330, 260), GUI.skin.box);
        GUILayout.Label($"ControllerLink  [{(UseKeyboard ? "KEYBOARD" : "UDP")}]  " +
                        (Connected ? "CONNECTED" : "DISCONNECTED"));
        if (!UseKeyboard)
        {
            GUILayout.Label($"controller {peer}   rx {rx}  sent {sentCount}");
            GUILayout.Label($"lost {lost}  stale {stale}  debug-dropped {dropped}");
            GUILayout.Label($"status: RFID {((lastStatus & 1) != 0 ? "ok" : "FAIL")}, " +
                            $"inputs {((lastStatus & 2) != 0 ? "ok" : "FAIL")}");
        }
        GUILayout.Label($"IN   pan {Pan01:0.000}  zoom {Zoom01:0.000}  radio {Radio01:0.000}");
        GUILayout.Label($"     last card {lastCard}");
        GUILayout.Label($"OUT  wind {wind:+0.00;-0.00}  strength {strength}  static {static01:0.00}");
        GUILayout.Label($"     alarm {alarm}  state {state}  cue #{cueCount} {cueId}");
        GUILayout.EndArea();
    }
}
