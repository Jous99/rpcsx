using System.Runtime.InteropServices;
using System.Windows.Threading;

namespace RpcsxLauncher;

public enum PadButton
{
    Left,
    Right,
    Up,
    Down,
    Confirm,
    Back,
    Settings,
}

// Polls the first XInput controller and reports button presses, with key
// repeat for held directions.
sealed class Gamepad
{
    [StructLayout(LayoutKind.Sequential)]
    struct XInputGamepad
    {
        public ushort Buttons;
        public byte LeftTrigger;
        public byte RightTrigger;
        public short ThumbLX;
        public short ThumbLY;
        public short ThumbRX;
        public short ThumbRY;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct XInputState
    {
        public uint PacketNumber;
        public XInputGamepad Gamepad;
    }

    [DllImport("xinput1_4.dll")]
    static extern uint XInputGetState(uint userIndex, out XInputState state);

    const ushort kDpadUp = 0x0001;
    const ushort kDpadDown = 0x0002;
    const ushort kDpadLeft = 0x0004;
    const ushort kDpadRight = 0x0008;
    const ushort kStart = 0x0010;
    const ushort kA = 0x1000;
    const ushort kB = 0x2000;
    const ushort kY = 0x8000;
    const short kStickThreshold = 16000;

    readonly DispatcherTimer timer;
    PadButton? held;
    DateTime nextRepeat;
    ushort previousButtons;
    bool available = true;
    bool connected;

    public event Action<PadButton>? Pressed;

    public Gamepad()
    {
        timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(16) };
        timer.Tick += (_, _) => Poll();
    }

    public void Start() => timer.Start();

    void Poll()
    {
        if (!available)
        {
            return;
        }

        XInputState state;
        try
        {
            if (XInputGetState(0, out state) != 0)
            {
                connected = false;
                return;
            }
        }
        catch (DllNotFoundException)
        {
            available = false;
            return;
        }

        var buttons = state.Gamepad.Buttons;
        if (!connected)
        {
            // Buttons and directions already held when the controller is
            // first seen are not presses.
            connected = true;
            previousButtons = buttons;
            held = Direction(buttons, state.Gamepad);
            nextRepeat = DateTime.MaxValue;
            return;
        }

        var pressed = (ushort)(buttons & ~previousButtons);
        previousButtons = buttons;

        if ((pressed & kA) != 0) Pressed?.Invoke(PadButton.Confirm);
        if ((pressed & kB) != 0) Pressed?.Invoke(PadButton.Back);
        if ((pressed & (kY | kStart)) != 0) Pressed?.Invoke(PadButton.Settings);

        var direction = Direction(buttons, state.Gamepad);
        var now = DateTime.UtcNow;
        if (direction != held)
        {
            held = direction;
            if (direction is { } first)
            {
                Pressed?.Invoke(first);
                nextRepeat = now.AddMilliseconds(380);
            }
        }
        else if (held is { } repeat && now >= nextRepeat)
        {
            Pressed?.Invoke(repeat);
            nextRepeat = now.AddMilliseconds(110);
        }
    }

    static PadButton? Direction(ushort buttons, XInputGamepad pad)
    {
        if ((buttons & kDpadLeft) != 0 || pad.ThumbLX < -kStickThreshold) return PadButton.Left;
        if ((buttons & kDpadRight) != 0 || pad.ThumbLX > kStickThreshold) return PadButton.Right;
        if ((buttons & kDpadUp) != 0 || pad.ThumbLY > kStickThreshold) return PadButton.Up;
        if ((buttons & kDpadDown) != 0 || pad.ThumbLY < -kStickThreshold) return PadButton.Down;
        return null;
    }
}
