#include "App.h"
#include <xam.h>
#include "Draw.h"
#include "Log.h"

namespace
{
    LONG g_width = 1280, g_height = 720;     // the interface's size (see ScreenWidth)

    RemoteAction RemoteKey( const XINPUT_KEYSTROKE& key )
    {
        switch( key.VirtualKey )
        {
        case VK_PAD_DPAD_UP: return REMOTE_UP;
        case VK_PAD_DPAD_DOWN: return REMOTE_DOWN;
        case VK_PAD_DPAD_LEFT: return REMOTE_LEFT;
        case VK_PAD_DPAD_RIGHT: return REMOTE_RIGHT;
        case VK_PAD_START:  // OK on the Universal Media Remote
        case VK_PAD_A: return REMOTE_SELECT;
        // XDK aliases B with TV and Y with Guide. Use the observed face-button HID codes.
        case VK_PAD_BACK: return REMOTE_BACK;  // Back on the remote acts like B
        case VK_PAD_B: return key.HidCode == 0x25 ? REMOTE_BACK : REMOTE_ACTION_COUNT;
        case VK_PAD_X: return REMOTE_X;
        case VK_PAD_Y: return key.HidCode == 0x26 ? REMOTE_Y : REMOTE_ACTION_COUNT;
        case VK_DISPLAY: return REMOTE_DISPLAY;
        case VK_DVDMENU: return REMOTE_DVD_MENU;
        case VK_INFO: return REMOTE_INFO;
        case VK_STOP: return REMOTE_STOP;
        case VK_PAUSE: return REMOTE_PAUSE;
        case VK_PLAY: return REMOTE_PLAY;
        case VK_REWIND: return REMOTE_SEEK_BACK;
        case VK_FASTFWD: return REMOTE_SEEK_FORWARD;
        case VK_REPLAY: return REMOTE_SKIP_BACK;
        case VK_SKIP: return REMOTE_SKIP_FORWARD;
        }
        return REMOTE_ACTION_COUNT;
    }

    WORD RemotePadButtons( unsigned actions )
    {
        static const WORD buttons[] = {
            XINPUT_GAMEPAD_DPAD_UP, XINPUT_GAMEPAD_DPAD_DOWN,
            XINPUT_GAMEPAD_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_RIGHT,
            XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y
        };
        WORD result = 0;
        for( int i = 0; i < REMOTE_STOP; ++i )
            if( actions & ( 1u << i ) )
                result |= buttons[i];
        return result;
    }
}

App::App() : m_pd3dDevice( NULL )
{
    ZeroMemory( &m_d3dpp, sizeof( m_d3dpp ) );
    m_d3dpp.BackBufferWidth = 1280;         // always 720p; the console scales to the TV
    m_d3dpp.BackBufferHeight = 720;
    m_d3dpp.BackBufferFormat = D3DFMT_A8R8G8B8;
    m_d3dpp.BackBufferCount = 1;
    m_d3dpp.MultiSampleType = D3DMULTISAMPLE_NONE;
    m_d3dpp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    m_d3dpp.EnableAutoDepthStencil = TRUE;
    m_d3dpp.AutoDepthStencilFormat = D3DFMT_D24S8;
    m_d3dpp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
}

#ifdef GPUPLAYER
#include "GpuH264.h"            // DeviceThreadFlag(): the D3D worker thread and buffering
#endif
static const DWORD DEVICE_FLAGS = 0;

void App::Run()
{
    // A console set to 4:3 (normal) letterboxes a 16:9 picture; a 4:3-shaped buffer fills the screen instead.
    XVIDEO_MODE video;
    XGetVideoMode( &video );
    if( !video.fIsWideScreen )
        m_d3dpp.BackBufferWidth = m_d3dpp.BackBufferHeight * 4 / 3;     // 960x720
    IDirect3D9* d3d = Direct3DCreate9( D3D_SDK_VERSION );
    HRESULT hr = d3d ? d3d->CreateDevice( 0, D3DDEVTYPE_HAL, NULL, DEVICE_FLAGS
#ifdef GPUPLAYER
                                                | GpuH264::DeviceThreadFlag()
#endif
                                                , &m_d3dpp, &m_pd3dDevice ) : E_FAIL;
    if( d3d )
        d3d->Release();
    if( FAILED( hr ) )
    {
        Log::Write( "Could not create the Direct3D device (0x%08X)", hr );
        return;
    }
    g_width = m_d3dpp.BackBufferWidth;
    g_height = m_d3dpp.BackBufferHeight;
    if( FAILED( Initialize() ) )
    {
        Log::Write( "Initialize failed" );
        return;
    }
    for( ;; )
    {
        Update();
        Render();
    }
}

int ScreenWidth() { return g_width; }

D3DRECT SafeArea()
{
    D3DRECT rc = { g_width / 10, g_height / 10, g_width * 9 / 10, g_height * 9 / 10 };
    return rc;
}

void FillGradient( DWORD top, DWORD bottom )
{
    const int bands = g_height / 4;
    for( int i = 0; i < bands; ++i )
    {
        float t = ( i + 0.5f ) / bands;
        DWORD c = 0xFF000000;
        for( int shift = 0; shift < 24; shift += 8 )
        {
            float a = (float)( ( top >> shift ) & 255 ), b = (float)( ( bottom >> shift ) & 255 );
            c |= (DWORD)( a + ( b - a ) * t + 0.5f ) << shift;
        }
        Draw::Rect( 0, (float)( i * g_height / bands ), (float)g_width, (float)( ( i + 1 ) * g_height / bands ), c );
    }
}

Pad* ReadPads()
{
    static Pad pad;
    static WORD last = 0;
    const SHORT DEAD = XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE;
    WORD buttons = 0;
    int lx = 0, ly = 0;
    for( DWORD i = 0; i < XUSER_MAX_COUNT; ++i )
    {
        XINPUT_STATE st;
        if( XInputGetState( i, &st ) != ERROR_SUCCESS )
            continue;
        buttons |= st.Gamepad.wButtons;
        if( st.Gamepad.sThumbLX > DEAD || st.Gamepad.sThumbLX < -DEAD )
            lx = st.Gamepad.sThumbLX;
        if( st.Gamepad.sThumbLY > DEAD || st.Gamepad.sThumbLY < -DEAD )
            ly = st.Gamepad.sThumbLY;
    }
    static RemoteKeys remote;
    const DWORD now = GetTickCount();
    remote.BeginFrame( now );
    const WORD previousRemote = RemotePadButtons( remote.held );
    for( int i = 0; i < 8; ++i )
    {
        XINPUT_KEYSTROKE key;
        if( XInputGetKeystroke( XUSER_INDEX_ANY, XINPUT_FLAG_REMOTE, &key ) != ERROR_SUCCESS )
            break;
        if( key.Flags & XINPUT_KEYSTROKE_REMOTE )
            remote.Update( RemoteKey( key ), ( key.Flags & XINPUT_KEYSTROKE_KEYDOWN ) != 0,
                           ( key.Flags & XINPUT_KEYSTROKE_KEYUP ) != 0,
                           ( key.Flags & XINPUT_KEYSTROKE_REPEAT ) != 0, now );
    }

    pad.wButtons = buttons | RemotePadButtons( remote.held );
    pad.wPressedButtons = ( buttons & ~last & ~previousRemote ) |
                          ( RemotePadButtons( remote.pressed ) & ~( buttons | last ) );
    pad.remoteHeld = remote.held;
    pad.remotePressed = remote.pressed;
    last = buttons;
    pad.sThumbLX = (SHORT)lx;
    pad.sThumbLY = (SHORT)ly;
    pad.fX1 = lx > 0 ? ( lx - DEAD ) / ( 32767.0f - DEAD ) : lx < 0 ? ( lx + DEAD ) / ( 32768.0f - DEAD ) : 0.0f;
    pad.fY1 = ly > 0 ? ( ly - DEAD ) / ( 32767.0f - DEAD ) : ly < 0 ? ( ly + DEAD ) / ( 32768.0f - DEAD ) : 0.0f;
    return &pad;
}
