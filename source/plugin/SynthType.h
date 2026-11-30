#pragma once

#if defined(__APPLE__)
 #include <TargetConditionals.h>
#endif

namespace retromulator
{
    // Commercial desktop builds run the firmware-free Nordic 2 (ROM/Nordic2.vst3) in place of the N2X emulation.
    // The value 4 stays, so sessions, automation and data folders carry over. GPL builds have no core 4.
#if defined(CUSTOM) && !(defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
    inline constexpr bool nordic2Hosted = true;
#else
    inline constexpr bool nordic2Hosted = false;
#endif

    // Commercial desktop builds run MiniD (ROM/MiniD.vst3) as core 16, where the CA-72 core was, so its sessions,
    // automation and banks carry over. Other builds have no core 16.
#if defined(CUSTOM) && !(defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
 #define RETRO_MINID_HOSTED 1
    inline constexpr bool miniDHosted = true;
#else
    inline constexpr bool miniDHosted = false;
#endif

    // Commercial desktop builds run Modubox (ROM/Modubox.vst3) as core 21. Other builds have no core 21.
#if defined(CUSTOM) && !(defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
 #define RETRO_MODUBOX_HOSTED 1
    inline constexpr bool moduboxHosted = true;
#else
    inline constexpr bool moduboxHosted = false;
#endif

    // Freeze renders the rack to a Bliss .zbp played by the Akai core. Licensed commercial desktop builds only.
#if defined(CUSTOM) && !(defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
 #define RETRO_FREEZE 1
#endif

    // Rack macros: 8 host parameters moving parameters on any rack. Commercial desktop builds only.
#if defined(CUSTOM) && !(defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
 #define RETRO_MACROS 1
#endif

    enum class SynthType
    {
        None = -1,
        VirusABC = 0,   // Virus A / B / C
        VirusTI  = 1,   // Virus TI / TI2
        MicroQ   = 2,   // Waldorf MicroQ / Q
        XT       = 3,   // Waldorf XT / Microwave XT
        NordN2X  = 4,   // Nord Lead A1X / A2X (N2X)
        JE8086   = 5,   // Roland JP-8000 / JP-8080 (Ronaldo)
        DX7      = 6,   // Yamaha DX7 (clean controller + VDX7 EGS/OPS model)
        AkaiS1000 = 7,  // Akai S1000 (SFZero sample player)
        OpenWurli = 8,  // Wurlitzer 200A (OpenWurli physical model)
        OPL3      = 9,  // Yamaha OPL3 / YMF262 (Nuked OPL3)
        SID       = 10, // Commodore 64 SID 6581/8580 (reSID)
        Ayumi     = 11, // AY-3-8910 / YM2149 PSG (Ayumi + Ym2149Synth voice engine)
        Emu88     = 12, // Roland SC-88 / 88VL / 88Pro / SC-8850 / SC-55mkII (Ronaldo 88emu)
        Trackermeister = 13, // XM / MOD (FT2 replayer) and S3M / IT (Schism player) module player
        Matrix    = 14, // Oberheim Matrix-1000 (clean controller + CEM3396 voice model)
        OpenB3    = 15, // Hammond B3 + Leslie (OpenB3 / setBfree Beatrix engine)
        CA72      = 16, // Minimoog Model D (CA-72 circuit model by Idle Foundry)
        OPL       = 17, // discoDSP OPL, hosted from ROM/OPL.vst3 (commercial builds only)
        Discovery = 18, // discoDSP Discovery player, hosted from ROM/Discovery.vst3 (commercial builds only)
        OBXd      = 19, // discoDSP OB-Xd 2, hosted from ROM/OB-Xd.vst3 (commercial builds only)
        NordLead1 = 20, // Nordic (Nord Lead 1), hosted from ROM/Nordic.vst3 (commercial builds only)
        Modubox   = 21, // discoDSP Modubox (Nord Modular G2 / G1 patches), hosted from ROM/Modubox.vst3 (commercial desktop builds only)

        Count
    };

    // Display order for the synth combo box (alphabetical).
    inline const SynthType* synthTypeDisplayOrder(int& count)
    {
        static const SynthType order[] = {
            SynthType::Emu88,
            SynthType::AkaiS1000,
            SynthType::Ayumi,
            SynthType::DX7,
            SynthType::JE8086,
            SynthType::Matrix,
            SynthType::MicroQ,
#ifdef RETRO_MINID_HOSTED
            SynthType::CA72,     // MiniD
#endif
#ifdef RETRO_MODUBOX_HOSTED
            SynthType::Modubox,
#endif
#ifdef CUSTOM
            SynthType::NordLead1,
            SynthType::NordN2X,  // Nordic 2
            SynthType::OBXd,
#endif
            SynthType::OPL3,
            SynthType::OpenB3,
            SynthType::OpenWurli,
            SynthType::SID,
            SynthType::Trackermeister,
            SynthType::VirusABC,
            SynthType::VirusTI,
            SynthType::XT,
        };
        count = static_cast<int>(sizeof(order) / sizeof(order[0]));
        return order;
    }

    inline const char* synthTypeName(SynthType t)
    {
        switch(t)
        {
            case SynthType::VirusABC: return "Virus ABC";
            case SynthType::VirusTI:  return "Virus TI";
            case SynthType::MicroQ:   return "MicroQ";
            case SynthType::XT:       return "XT";
            case SynthType::NordN2X:  return nordic2Hosted ? "Nordic 2" : "Nord N2X";
            case SynthType::NordLead1: return "Nordic";
            case SynthType::JE8086:   return "JE-8086";
            case SynthType::DX7:       return "DX7";
            case SynthType::AkaiS1000: return "Akai S1000";
            case SynthType::OpenWurli: return "OpenWurli";
            case SynthType::OPL3:      return "OPL3";
            case SynthType::SID:       return "SID";
            case SynthType::Ayumi:     return "Ayumi";
            case SynthType::Emu88:     return "88emu";
            case SynthType::Trackermeister: return "Tracker";
            case SynthType::Matrix:    return "Matrix";
            case SynthType::OpenB3:    return "OpenB3";
            case SynthType::CA72:      return "MiniD";
            case SynthType::OPL:       return "OPL3";
            case SynthType::Discovery: return "Discovery";
            case SynthType::OBXd:      return "OB-Xd 2";
            case SynthType::Modubox:   return "Modubox";
            default:                   return "None";
        }
    }

    // A discoDSP plugin run from ROM/<name>.vst3 rather than an emulator built in.
    inline bool isHostedCore(SynthType t)
    {
        return t == SynthType::NordLead1 || t == SynthType::OBXd || (nordic2Hosted && t == SynthType::NordN2X)
            || (miniDHosted && t == SynthType::CA72) || (moduboxHosted && t == SynthType::Modubox);
    }


    // Name of the core's data folder and settings keys. Fixed once shipped, so a core can be
    // renamed in the menu without moving anyone's files.
    inline const char* synthFolderName(SynthType t)
    {
        switch(t)
        {
            case SynthType::OPL3: return "OPL3";
            case SynthType::OBXd: return "OB-Xd";   // the hosted plugin keeps its data there
            case SynthType::NordN2X: return "Nord N2X";
            case SynthType::CA72: return "CA-72";     // the old core's settings keys; MiniD keeps its banks in its own folder
            default:              return synthTypeName(t);
        }
    }
}
