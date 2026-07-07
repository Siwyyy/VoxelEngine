#pragma once

#include <cstdint>

namespace voxl
{
    enum class MouseCode : uint8_t
    {
        Button1 = 0u,
        Button2 = 1u,
        Button3 = 2u,
        Button4 = 3u,
        Button5 = 4u,
        Button6 = 5u,
        Button7 = 6u,
        Button8 = 7u,
        Last    = Button8,
        Left    = Button1,
        Right   = Button2,
        Middle  = Button3
    };

    enum class KeyCode : uint16_t
    {
        // From glfw3.h
        Space        = 32u,
        Apostrophe   = 39u, /* ' */
        Comma        = 44u, /* , */
        Minus        = 45u, /* - */
        Period       = 46u, /* . */
        Slash        = 47u, /* / */
        D0           = 48u,
        D1           = 49u,
        D2           = 50u,
        D3           = 51u,
        D4           = 52u,
        D5           = 53u,
        D6           = 54u,
        D7           = 55u,
        D8           = 56u,
        D9           = 57u,
        Semicolon    = 59u, /* ; */
        Equal        = 61u, /* = */
        A            = 65u,
        B            = 66u,
        C            = 67u,
        D            = 68u,
        E            = 69u,
        F            = 70u,
        G            = 71u,
        H            = 72u,
        I            = 73u,
        J            = 74u,
        K            = 75u,
        L            = 76u,
        M            = 77u,
        N            = 78u,
        O            = 79u,
        P            = 80u,
        Q            = 81u,
        R            = 82u,
        S            = 83u,
        T            = 84u,
        U            = 85u,
        V            = 86u,
        W            = 87u,
        X            = 88u,
        Y            = 89u,
        Z            = 90u,
        LeftBracket  = 91u,  /* [ */
        Backslash    = 92u,  /* \ */
        RightBracket = 93u,  /* ] */
        GraveAccent  = 96u,  /* ` */
        World1       = 161u, /* non-US #1 */
        World2       = 162u, /* non-US #2 */
        Escape       = 256u,
        Enter        = 257u,
        Tab          = 258u,
        Backspace    = 259u,
        Insert       = 260u,
        Delete       = 261u,
        Right        = 262u,
        Left         = 263u,
        Down         = 264u,
        Up           = 265u,
        PageUp       = 266u,
        PageDown     = 267u,
        Home         = 268u,
        End          = 269u,
        CapsLock     = 280u,
        ScrollLock   = 281u,
        NumLock      = 282u,
        PrintScreen  = 283u,
        Pause        = 284u,
        F1           = 290u,
        F2           = 291u,
        F3           = 292u,
        F4           = 293u,
        F5           = 294u,
        F6           = 295u,
        F7           = 296u,
        F8           = 297u,
        F9           = 298u,
        F10          = 299u,
        F11          = 300u,
        F12          = 301u,
        F13          = 302u,
        F14          = 303u,
        F15          = 304u,
        F16          = 305u,
        F17          = 306u,
        F18          = 307u,
        F19          = 308u,
        F20          = 309u,
        F21          = 310u,
        F22          = 311u,
        F23          = 312u,
        F24          = 313u,
        F25          = 314u,
        KP_0         = 320u,
        KP_1         = 321u,
        KP_2         = 322u,
        KP_3         = 323u,
        KP_4         = 324u,
        KP_5         = 325u,
        KP_6         = 326u,
        KP_7         = 327u,
        KP_8         = 328u,
        KP_9         = 329u,
        KP_Decimal   = 330u,
        KP_Divide    = 331u,
        KP_Multiply  = 332u,
        KP_Subtract  = 333u,
        KP_Add       = 334u,
        KP_Enter     = 335u,
        KP_Equal     = 336u,
        LeftShift    = 340u,
        LeftControl  = 341u,
        LeftAlt      = 342u,
        LeftSuper    = 343u,
        RightShift   = 344u,
        RightControl = 345u,
        RightAlt     = 346u,
        RightSuper   = 347u,
        Menu         = 348u
    };
} // namespace voxl
