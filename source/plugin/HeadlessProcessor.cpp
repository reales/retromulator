#include "HeadlessProcessor.h"
#ifdef CUSTOM
#  include "../custom/RetroEditor.h"
#else
#  include "BasicEditor.h"
#endif
#include "MinimalController.h"
#include "SynthFactory.h"
#include "ParameterPool.h"
#ifdef RETRO_MACROS
#  include "../custom/macro/MacroEngine.h"
#endif
#include "BinaryData.h"

#include "synthLib/deviceException.h"
#include "synthLib/midiToSysex.h"
#include "jucePluginLib/dummydevice.h"
#include "baseLib/binarystream.h"

#include "nord/n2x/n2xLib/n2xstate.h"
#include "nord/n2x/n2xLib/n2xromloader.h"
#include "mqLib/mqmiditypes.h"
#include "mqLib/romloader.h"
#include "xtLib/xtMidiTypes.h"
#include "xtLib/xtRomLoader.h"
#include "ronaldo/je8086/jeLib/state.h"
#include "ronaldo/je8086/jeLib/romloader.h"
#include "ronaldo/88emu/88lib/romloader.h"
#include "ronaldo/88emu/88lib/hardwareDevice.h"
#include "ronaldo/88emu/88emuplayer/midifile.hpp"
#include "Emu88Tones.h"
#include "Mp3Encoder.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include "virusLib/romloader.h"
#include "virusLib/romfile.h"
#include "dx7Lib/device.h"
#include "matrixLib/device.h"
#include "matrixLib/patch.h"
#include "matrixLib/romBankGenerator.h"
#include "virusLib/deviceModel.h"
#include "virusLib/microcontrollerTypes.h"
#ifdef CUSTOM
#include "virusLib/presetConverter.h"
#include "board/MidiInParser.h"
#include "board/Board.h"
#include "board/SlotLinks.h"
#include "hosted/HostedDevice.h"
#include "fx/FxChain.h"
#include "rack/RackHost.h"
#include "LicenseChecker.h"
#endif
#ifdef RETRO_FREEZE
#include "freeze/FreezeRenderer.h"
#include "freeze/FreezePlan.h"
#include "freeze/ZbpWriter.h"
#endif
#include "synthLib/romLoader.h"

#include "akaiLib/device.h"
#include "openWurliLib/device.h"
#include "opl3Lib/device.h"
#include "trackerLib/device.h"
#include "sidLib/device.h"
#include "ayumiLib/device.h"
#include "openB3Lib/device.h"

#include <cstring>
#include <fstream>
#include <sys/stat.h>

#ifdef _WIN32
#  include <direct.h>
#  define MKDIR(p) _mkdir(p)
#else
#  include <unistd.h>
#  define MKDIR(p) mkdir(p, 0755)
#endif

namespace retromulator
{
    // ── Data folder helpers ───────────────────────────────────────────────────

    static void makeDirsRecursive(const std::string& path)
    {
        std::string cur;
        for(const char c : path)
        {
            cur += c;
            if(c == '/' || c == '\\')
                MKDIR(cur.c_str());
        }
        MKDIR(cur.c_str());
    }

    std::string HeadlessProcessor::getDataFolder()
    {
#if defined(_WIN32)
        const char* docs = std::getenv("USERPROFILE");
        if(!docs) docs = "";
        return std::string(docs) + "\\Documents\\discoDSP\\Retromulator\\";
#elif defined(__APPLE__)
        const char* home = std::getenv("HOME");
        if(!home) home = "";
        return std::string(home) + "/Library/Application Support/discoDSP/Retromulator/";
#else
        const char* home = std::getenv("HOME");
        if(!home) home = "";
        return std::string(home) + "/Documents/discoDSP/Retromulator/";
#endif
    }

    bool HeadlessProcessor::ensureDataDirectory(const juce::File& dir)
    {
        if(dir.isDirectory())
            return true;
        if(dir.existsAsFile() && dir.getSize() == 0)
            dir.deleteFile();
        return dir.createDirectory();
    }

    std::string HeadlessProcessor::getSynthDataFolder(SynthType type)
    {
        return getDataFolder() + synthFolderName(type) + "/";
    }

    static juce::File getSettingsFile()
    {
        return juce::File(juce::String(HeadlessProcessor::getDataFolder()) + "settings.xml");
    }

    static juce::String makeSettingsKey(SynthType type)
    {
        return juce::String("lastLoadFolder_" + juce::String(synthFolderName(type)))
            .replaceCharacter(' ', '_');
    }

    std::string HeadlessProcessor::getLastLoadFolder(SynthType type)
    {
        const auto file = getSettingsFile();
        if(!file.existsAsFile()) return {};

        if(const auto xml = juce::XmlDocument::parse(file))
        {
            const auto val = xml->getStringAttribute(makeSettingsKey(type));
            if(val.isNotEmpty() && juce::File(val).isDirectory())
                return val.toStdString();
        }
        return {};
    }

    void HeadlessProcessor::setLastLoadFolder(SynthType type, const std::string& folder)
    {
        const auto file = getSettingsFile();
        std::unique_ptr<juce::XmlElement> xml;

        if(file.existsAsFile())
            xml = juce::XmlDocument::parse(file);

        if(!xml)
            xml = std::make_unique<juce::XmlElement>("RetromulatorSettings");

        xml->setAttribute(makeSettingsKey(type), juce::String(folder));
        xml->writeTo(file);
    }

    // ── Persistent editor size (settings.xml) ───────────────────────────────

    void HeadlessProcessor::loadEditorSizeFromSettings()
    {
        const auto file = getSettingsFile();
        if(!file.existsAsFile()) return;

        if(const auto xml = juce::XmlDocument::parse(file))
        {
            const int w = xml->getIntAttribute("editorWidth", 0);
            const int h = xml->getIntAttribute("editorHeight", 0);
            if(w > 0 && h > 0)
            {
                m_savedEditorWidth  = w;
                m_savedEditorHeight = h;
            }
        }
    }

    void HeadlessProcessor::saveEditorSizeToSettings(int w, int h)
    {
        const auto file = getSettingsFile();
        std::unique_ptr<juce::XmlElement> xml;

        if(file.existsAsFile())
            xml = juce::XmlDocument::parse(file);

        if(!xml)
            xml = std::make_unique<juce::XmlElement>("RetromulatorSettings");

        xml->setAttribute("editorWidth",  w);
        xml->setAttribute("editorHeight", h);
        xml->writeTo(file);
    }

    static bool readSettingsBool(const char* attribute, const bool fallback)
    {
        const auto file = getSettingsFile();
        if(file.existsAsFile())
            if(const auto xml = juce::XmlDocument::parse(file))
                return xml->getBoolAttribute(attribute, fallback);
        return fallback;
    }

    static double readSettingsDouble(const char* attribute, const double fallback)
    {
        const auto file = getSettingsFile();
        if(file.existsAsFile())
            if(const auto xml = juce::XmlDocument::parse(file))
                return xml->getDoubleAttribute(attribute, fallback);
        return fallback;
    }

    static void writeSettingsDouble(const char* attribute, const double value)
    {
        const auto file = getSettingsFile();
        std::unique_ptr<juce::XmlElement> xml;
        if(file.existsAsFile())
            xml = juce::XmlDocument::parse(file);
        if(!xml)
            xml = std::make_unique<juce::XmlElement>("RetromulatorSettings");

        xml->setAttribute(attribute, value);
        xml->writeTo(file);
    }

    static void writeSettingsBool(const char* attribute, const bool value)
    {
        const auto file = getSettingsFile();
        std::unique_ptr<juce::XmlElement> xml;
        if(file.existsAsFile())
            xml = juce::XmlDocument::parse(file);
        if(!xml)
            xml = std::make_unique<juce::XmlElement>("RetromulatorSettings");

        xml->setAttribute(attribute, value);
        xml->writeTo(file);
    }

    // ── GPL boundary helpers ─────────────────────────────────────────────────
    // These three functions exist solely to keep GPL-specific headers (per-synth
    // ROM loaders, synthLib::DeviceError) out of source/custom/RetroEditor.cpp.
    // HeadlessProcessor is part of the GPL source distribution; RetroEditor is not.
    // The editor calls these plain-bool / plain-string wrappers so that
    // source/custom/ has zero GPL includes and can be treated as an independent work.

    bool HeadlessProcessor::isFirmwareMissing() const
    {
        return m_deviceError == synthLib::DeviceError::FirmwareMissing;
    }

    bool HeadlessProcessor::hasDeviceError() const
    {
        return m_deviceError != synthLib::DeviceError::None;
    }

    bool HeadlessProcessor::isRomValid(SynthType type)
    {
        switch(type)
        {
        case SynthType::VirusABC: return virusLib::ROMLoader::findROM(virusLib::DeviceModel::ABC).isValid();
        case SynthType::VirusTI:  return virusLib::ROMLoader::findROM(virusLib::DeviceModel::TI).isValid();
        case SynthType::MicroQ:   return mqLib::RomLoader::findROM().isValid();
        case SynthType::XT:       return xt::RomLoader::findROM().isValid();
        case SynthType::NordN2X:  return nordic2Hosted || n2x::RomLoader::findROM().isValid();
        case SynthType::JE8086:   return jeLib::RomLoader::findROM().isValid();
        case SynthType::DX7:       return true; // runs firmware-free, never loads a ROM
        case SynthType::Matrix:    return true; // runs firmware-free, never loads a ROM
        case SynthType::Emu88:
        {
            // Content-identified sets; rescan so a dump the user just imported is seen.
            const auto inventory = emu88Lib::RomLoader::rescan();
            for(uint32_t i = 0; i < emu88Lib::deviceModelCount(); ++i)
            {
                if(inventory.isComplete(emu88Lib::RomLoader::toRomDevice(static_cast<emu88Lib::DeviceModel>(i))))
                    return true;
            }
            return false;
        }
        case SynthType::AkaiS1000: return true; // No ROM needed
        default:                   return false;
        }
    }

    void HeadlessProcessor::addRomSearchPath(const std::string& path, const bool recursive)
    {
        synthLib::RomLoader::addSearchPath(path, recursive);
    }
    // ── End GPL boundary helpers ─────────────────────────────────────────────

    std::string HeadlessProcessor::copySysexToDataFolder(const std::string& sourcePath)
    {
        if(sourcePath.empty())
            return {};

        const auto sep = sourcePath.find_last_of("/\\");
        const std::string filename = (sep == std::string::npos) ? sourcePath : sourcePath.substr(sep + 1);

        const std::string destDir  = getSynthDataFolder(m_synthType);
        const std::string destPath = destDir + filename;

        // If the file is already anywhere inside the synth data folder
        // (including subfolders), don't copy it — just return the original path.
        // Use juce::File::isAChildOf for case-insensitive, separator-agnostic comparison.
        {
            const juce::File src(sourcePath);
            const juce::File dir(destDir);
            if(src.isAChildOf(dir) || src == dir)
                return sourcePath;
        }

        makeDirsRecursive(destDir);

        std::ifstream src(sourcePath, std::ios::binary);
        if(!src.is_open())
        {
            fprintf(stderr, "[Retromulator] Cannot open sysex source: %s\n", sourcePath.c_str());
            return {};
        }

        std::ofstream dst(destPath, std::ios::binary | std::ios::trunc);
        if(!dst.is_open())
        {
            fprintf(stderr, "[Retromulator] Cannot write sysex to: %s\n", destPath.c_str());
            return {};
        }

        dst << src.rdbuf();
        return destPath;
    }

    // ── Virus ABC / TI sysex detection ──────────────────────────────────────

    SynthType HeadlessProcessor::detectVirusType(const std::vector<synthLib::SysexBuffer>& messages)
    {
        // Access Music manufacturer: F0 00 20 33
        // Byte [4] = product (always 0x01 in practice for both ABC and TI)
        // Byte [6] = command  (0x10 = DUMP_SINGLE)
        // ABC single dump body: 256 bytes → total sysex ~267 bytes (F0 + header + 256 + cs + F7)
        // TI  single dump body: 512 bytes → total sysex ~524 bytes (F0 + header + 256 + cs + 256 + cs + F7)
        // Threshold: anything > 400 bytes is TI.

        size_t virusCount = 0;
        size_t totalSize  = 0;

        for(const auto& msg : messages)
        {
            if(msg.size() >= 9 &&
               msg[0] == 0xF0 && msg[1] == 0x00 && msg[2] == 0x20 && msg[3] == 0x33 &&
               msg[6] == 0x10) // DUMP_SINGLE
            {
                ++virusCount;
                totalSize += msg.size();
            }
        }

        if(virusCount == 0)
            return SynthType::None;

        const size_t avgSize = totalSize / virusCount;
        return (avgSize > 400) ? SynthType::VirusTI : SynthType::VirusABC;
    }

    std::string HeadlessProcessor::copySysexToFolder(const std::string& sourcePath, SynthType targetType)
    {
        if(sourcePath.empty())
            return {};

        const auto sep = sourcePath.find_last_of("/\\");
        const std::string filename = (sep == std::string::npos) ? sourcePath : sourcePath.substr(sep + 1);

        const std::string destDir  = getSynthDataFolder(targetType);
        const std::string destPath = destDir + filename;

        // Already in the target folder?
        {
            const juce::File src(sourcePath);
            const juce::File dir(destDir);
            if(src.isAChildOf(dir) || src == dir)
                return sourcePath;
        }

        makeDirsRecursive(destDir);

        std::ifstream src(sourcePath, std::ios::binary);
        if(!src.is_open()) return {};

        std::ofstream dst(destPath, std::ios::binary | std::ios::trunc);
        if(!dst.is_open()) return {};

        dst << src.rdbuf();
        return destPath;
    }

    // ── JE-8086 ROM preset extraction ────────────────────────────────────────
    // Extracts factory patches and performances from the ROM and writes them as
    // .syx files into the JE-8086 data folder so the bank combo can browse them.
    // Banks are named "!ROM Patches A.syx", "!ROM Patches B.syx", …
    // and "!ROM Performances A.syx", "!ROM Performances B.syx", …
    // The "!" prefix sorts them before any user-imported files in the bank combo.
    // Files are only written if they don't already exist.

    static void extractRomPresets(const std::string& destFolder)
    {
        const auto rom = jeLib::RomLoader::findROM();
        if(!rom.isValid())
            return;

        std::vector<std::vector<jeLib::Rom::Preset>> banks;
        rom.getPresets(banks);
        if(banks.empty())
            return;

        makeDirsRecursive(destFolder);

        // Determine how many patch banks vs performance banks there are.
        // Patches: 64 per bank; performances: 64 per bank, always come after patches.
        // Rack has 8 patch banks (512 patches) + 4 perf banks (256 perfs).
        // Keyboard has 2 patch banks (128 patches) + 1 perf bank (64 perfs).
        const bool rack = (rom.getDeviceType() == jeLib::DeviceType::Rack);
        const int patchBanks = rack ? 8 : 2;

        for(int b = 0; b < static_cast<int>(banks.size()); ++b)
        {
            const auto& bank = banks[static_cast<size_t>(b)];

            const bool isPerf = (b >= patchBanks);
            const int  letter = b - (isPerf ? patchBanks : 0);
            const char suffix = static_cast<char>('A' + letter);

            const std::string filename = destFolder
                + (isPerf ? "!ROM Performances " : "!ROM Patches ")
                + suffix + ".syx";

            // Skip if already extracted.
            {
                std::ifstream check(filename, std::ios::binary);
                if(check.is_open())
                    continue;
            }

            std::ofstream f(filename, std::ios::binary | std::ios::trunc);
            if(!f.is_open())
            {
                fprintf(stderr, "[Retromulator] Cannot write ROM bank: %s\n", filename.c_str());
                continue;
            }

            for(const auto& preset : bank)
            {
                for(const auto& msg : preset)
                {
                    if(!msg.empty())
                        f.write(reinterpret_cast<const char*>(msg.data()),
                                static_cast<std::streamsize>(msg.size()));
                }
            }
        }
    }

    // ── Virus ABC/TI ROM preset extraction ───────────────────────────────────
    // Extracts factory singles from the Virus ROM into per-bank .syx files.
    // Banks are named "!ROM Bank A.syx", "!ROM Bank B.syx", etc.
    // Each message is a standard Virus DUMP_SINGLE sysex targeting bank N,
    // so the existing sendBankMessage EditBuffer redirect plays it immediately.
    // Files are only written if they don't already exist.

    static void extractVirusRomPresets(const std::string& destFolder,
                                       const virusLib::DeviceModel model)
    {
        const auto rom = virusLib::ROMLoader::findROM(model);
        if(!rom.isValid())
            return;

        makeDirsRecursive(destFolder);

        const uint32_t bankCount    = virusLib::ROMFile::getRomBankCount(model);
        const uint32_t presetsPerBank = rom.getPresetsPerBank();
        const uint32_t presetSize   = rom.getSinglePresetSize();
        const bool     isTI         = rom.isTIFamily();

        // Virus sysex single dump header: F0 00 20 33 01 <devId> 10 <bank> <prog>
        // Checksum covers bytes [5..end-1], masked to 0x7F.
        // ABC:  256-byte preset → 1 block, 1 checksum
        // TI:   512-byte preset → 2 × 256-byte blocks, each with its own checksum
        const auto calcCs = [](const synthLib::SysexBuffer& s) -> uint8_t
        {
            uint8_t cs = 0;
            for(size_t i = 5; i < s.size(); ++i)
                cs += s[i];
            return cs & 0x7f;
        };

        for(uint32_t b = 0; b < bankCount; ++b)
        {
            const char letter = static_cast<char>('A' + b);
            const std::string filename = destFolder + "!ROM Bank " + letter + ".syx";

            {
                std::ifstream check(filename, std::ios::binary);
                if(check.is_open())
                    continue;
            }

            std::ofstream f(filename, std::ios::binary | std::ios::trunc);
            if(!f.is_open())
            {
                fprintf(stderr, "[Retromulator] Cannot write Virus ROM bank: %s\n", filename.c_str());
                continue;
            }

            bool anyWritten = false;
            for(uint32_t p = 0; p < presetsPerBank; ++p)
            {
                virusLib::ROMFile::TPreset preset{};
                if(!rom.getSingle(static_cast<int>(b), static_cast<int>(p), preset))
                    continue;

                // bank MIDI byte: EditBuffer=0, A=1, B=2, ...
                const uint8_t bankByte    = static_cast<uint8_t>(b + 1);
                const uint8_t programByte = static_cast<uint8_t>(p & 0x7f);

                synthLib::SysexBuffer sysex = {
                    0xf0, 0x00, 0x20, 0x33, 0x01,
                    virusLib::OMNI_DEVICE_ID,
                    0x10,        // DUMP_SINGLE
                    bankByte,
                    programByte
                };

                if(isTI)
                {
                    // Two 256-byte halves, each followed by its own checksum
                    for(size_t j = 0; j < 256; ++j)
                        sysex.push_back(preset[j]);
                    sysex.push_back(calcCs(sysex));
                    for(size_t j = 256; j < presetSize; ++j)
                        sysex.push_back(preset[j]);
                    sysex.push_back(calcCs(sysex));
                }
                else
                {
                    for(size_t j = 0; j < presetSize; ++j)
                        sysex.push_back(preset[j]);
                    sysex.push_back(calcCs(sysex));
                }

                sysex.push_back(0xf7);

                f.write(reinterpret_cast<const char*>(sysex.data()),
                        static_cast<std::streamsize>(sysex.size()));
                anyWritten = true;
            }

            if(!anyWritten)
            {
                // ROM had no presets for this bank — remove the empty file
                f.close();
                std::remove(filename.c_str());
            }
        }
    }

    // ── Constructor ───────────────────────────────────────────────────────────

    // Defined ahead of the constructor: the unique_ptr member needs the complete type.
    struct HeadlessProcessor::PlaylistTimer final : juce::Timer
    {
        explicit PlaylistTimer(HeadlessProcessor& p) : proc(p) {}
        ~PlaylistTimer() override { stopTimer(); }

        void timerCallback() override { proc.onPlaylistTimer(); }

        HeadlessProcessor& proc;
    };

    // The transport notes and a song's end arrive on the audio thread; loading the next
    // entry belongs here.
    void HeadlessProcessor::onPlaylistTimer()
    {
        if(m_renderActive.load())
            return;

        if(auto* dev = getTrackerDevice(); dev && isTrackerPlaylistMode())
        {
            if(const int step = dev->consumePlaylistStep())
                stepTrackerPlaylist(step);
            else if(dev->consumeSongFinished())
            {
                if(!(m_trackerStopAtEnd && m_trackerOrder.isLast(m_trackerPlaylistIndex)))
                    stepTrackerPlaylist(+1);
            }
        }
        else if(m_synthType == SynthType::Emu88 && isMidiPlaylistMode())
        {
            if(const int step = m_midiPlaylistStep.exchange(0))
                stepMidiPlaylist(step);
            else if(m_midiSongFinished.exchange(false))
            {
                if(!(m_midiStopAtEnd && m_midiOrder.isLast(m_midiPlaylistIndex)))
                    stepMidiPlaylist(+1);
            }
        }
    }

    struct HeadlessProcessor::CoreAsync final : juce::AsyncUpdater
    {
        explicit CoreAsync(HeadlessProcessor& p) : proc(p) {}
        ~CoreAsync() override { cancelPendingUpdate(); }

        void handleAsyncUpdate() override
        {
            proc.applyMatrixProgramChange();
            proc.syncTrackerLoopParams();
        }

        HeadlessProcessor& proc;
    };

    // Audio thread. The core never sees these: its own bank switch would race the
    // edit buffer the plugin sends for the loaded bank file.
    void HeadlessProcessor::filterMatrixProgramChanges(juce::MidiBuffer& midi)
    {
        bool changed = false;
        juce::MidiBuffer kept;
        for(const auto meta : midi)
        {
            const auto m = meta.getMessage();
            // MSB picks the bank file; hosts send LSB 0 right after it, so LSB is dropped.
            // CC3 does the same for hosts that keep bank select back (Logic)
            const int ccNum = m.isController() ? m.getControllerNumber() : -1;
            if(ccNum == 0 || ccNum == 32 || ccNum == 3)
            {
                if(ccNum != 32)
                    m_matrixBankSelect.store(m.getControllerValue());
                continue;
            }
            if(m.isProgramChange())
            {
                m_matrixPendingProgram.store(((m_matrixBankSelect.load() + 1) << 8) | m.getProgramChangeNumber());
                changed = true;
                continue;
            }
            kept.addEvent(m, meta.samplePosition);
        }
        if(kept.getNumEvents() == midi.getNumEvents())
            return;
        midi.swapWith(kept);
        if(changed && m_coreAsync)
            m_coreAsync->triggerAsyncUpdate();
    }

    void HeadlessProcessor::applyMatrixProgramChange()
    {
        const int pending = m_matrixPendingProgram.exchange(-1);
        if(pending < 0 || m_synthType != SynthType::Matrix || m_renderActive.load())
            return;

        const int bank = (pending >> 8) - 1;
        const int program = pending & 0x7f;

        if(bank >= 0)
        {
            juce::Array<juce::File> files;
            juce::File(getSynthDataFolder(SynthType::Matrix)).findChildFiles(files, juce::File::findFiles, false,
                                                                              "*.syx;*.mid;*.bin;*.pfm");
            files.sort();
            if(bank >= files.size())
                return;
            const auto& f = files.getReference(bank);
            if(f.getFullPathName().toStdString() != m_sysexFilePath)
            {
                loadPresetFromFile(f.getFullPathName().toStdString(), f.getFileNameWithoutExtension().toStdString(), program);
                return;
            }
        }

        // No bank file loaded: the core plays its own patch memory
        if(getProgramCount() == 0)
        {
            getPlugin().addMidiEvent(synthLib::SMidiEvent(synthLib::MidiEventSource::Editor,
                synthLib::M_PROGRAMCHANGE, static_cast<uint8_t>(program), 0));
            return;
        }
        if(program < getProgramCount() && program != m_currentProgram)
            selectProgram(program);
    }

    void HeadlessProcessor::syncTrackerLoopParams()
    {
        auto* dev = getTrackerDevice();
        if(!dev || !m_paramPool)
            return;
        for(const int which : {trackerLib::Device::kLoopIn, trackerLib::Device::kLoopOut})
            m_paramPool->setNativeSlotValue(which, dev->getLoopPoint(which), true, false);
    }

    void HeadlessProcessor::updatePlaylistTimer()
    {
        if(isTrackerPlaylistMode() || isMidiPlaylistMode())
        {
            if(!m_playlistTimer)
                m_playlistTimer = std::make_unique<PlaylistTimer>(*this);
            m_playlistTimer->startTimerHz(20);
        }
        else if(m_playlistTimer)
            m_playlistTimer->stopTimer();
    }

    HeadlessProcessor::HeadlessProcessor([[maybe_unused]] const bool withMacros)
        : pluginLib::Processor(
            BusesProperties()
                .withInput ("Input",  juce::AudioChannelSet::stereo(), false)
                .withOutput("Output", juce::AudioChannelSet::stereo(), true),
            pluginLib::Processor::Properties{
                "Retromulator",   // name
                "discoDSP",       // vendor
                true,             // isSynth
                true,             // wantsMidiInput
                true,             // producesMidiOut: board echo and core output, both opt-in
                false,            // isMidiEffect
                "RtMU",           // plugin4CC
                "",               // lv2Uri
                pluginLib::Processor::BinaryDataRef{   // parameter descriptions
                    BinaryData::namedResourceListSize,
                    BinaryData::originalFilenames,
                    BinaryData::namedResourceList,
                    BinaryData::getNamedResource
                }
            })
    {
        m_dx7Fn = dx7Emu::Device::defaults();
        getController();

        setMidiOutCore(readSettingsBool("midiOutCoreOutput", false), false);

        // Host parameters must exist before the host queries the tree.
        m_paramPool = std::make_unique<ParameterPool>(*this);
        m_paramPool->setCore(SynthType::None);
#ifdef CUSTOM
        m_board = std::make_unique<board::Board>(
            [this](std::vector<uint8_t> bytes)
            {
                synthLib::SMidiEvent ev(synthLib::MidiEventSource::Editor);
                if(!bytes.empty() && bytes.front() == 0xf0)
                {
                    ev.sysex = std::move(bytes);
                    ev.a = 0xf0;
                }
                else if(bytes.size() == 3)
                {
                    ev.a = bytes[0];
                    ev.b = bytes[1];
                    ev.c = bytes[2];
                }
                addMidiEvent(ev);
                if(m_midiInParser)
                    m_midiInParser->queueEcho(ev.sysex.empty() ? &ev.a : ev.sysex.data(),
                                              ev.sysex.empty() ? 3 : ev.sysex.size());
            },
            [this](const int slot, const int value)
            {
                if(m_paramPool)
                    m_paramPool->setSlotMirrored(slot, value);
            },
            [this](const int slot)
            {
                return m_paramPool ? m_paramPool->getSlotMidiValue(slot) : -1;
            },
            [this](const int native, const int value, const int part)
            {
                if(!m_paramPool)
                    return;
                std::vector<synthLib::SMidiEvent> sent;
                m_paramPool->sendNative(native, value, &sent, part);
                if(m_midiInParser)
                    for(const auto& ev : sent)
                    {
                        const uint8_t shortMsg[3] = {ev.a, ev.b, ev.c};
                        m_midiInParser->queueEcho(ev.sysex.empty() ? shortMsg : ev.sysex.data(),
                                                  ev.sysex.empty() ? 3 : ev.sysex.size());
                    }
            },
            [this](const std::vector<std::vector<uint8_t>>& messages, const std::function<void(int, int, int)>& out)
            {
                if(m_paramPool)
                    m_paramPool->readNatives(messages, out);
            });
        m_board->onPartsChanged = [this] { boardPartsChanged(); };
        // host automation on a slot linked to a SysEx board parameter: any thread, so it
        // only encodes from the (immutable) map and queues the message
        m_paramPool->setBoardSender([this](const int param, const int value)
        {
            const auto* map = m_board->map();
            if(!map || param < 0 || param >= static_cast<int>(map->params().size()))
                return;
            uint8_t bytes[64];
            const auto size = map->encode(map->params()[static_cast<size_t>(param)], value, 0, bytes, sizeof(bytes));
            if(!size)
                return;
            synthLib::SMidiEvent ev(synthLib::MidiEventSource::Editor);
            ev.sysex.assign(bytes, bytes + size);
            ev.a = 0xf0;
            addMidiEvent(ev);
        });
        m_fxChain = std::make_unique<fx::Chain>();
        m_rackHost = std::make_unique<rack::RackHost>(*this);
#ifdef RETRO_MACROS
        if(withMacros)
        {
            m_macros = std::make_unique<macro::Engine>(*this);
            m_rackHost->onRackRemoved = [this](const int index) { m_macros->rackRemoved(index); };
        }
        m_board->modulation = [this](const int param, const int part)
        {
            auto* macros = findMacros();
            return macros ? macros->getModulation(*this, param, part) : std::nanf("");
        };
        m_board->modulationActive = [this]
        {
            auto* macros = findMacros();
            return macros && macros->isShown();
        };
#else
        juce::ignoreUnused(withMacros);
#endif
        m_midiInParser = std::make_unique<board::MidiInParser>(
            [this](const std::string& name) -> std::string
            {
                if(const auto res = findResource(name))
                    return {res->first, res->second};
                return {};
            },
            [this](const int param, const int value)
            {
                m_board->setFromMidi(param, value);
            },
            [this](const SynthType type)
            {
                // every rack sees the same host MIDI, so only the owner follows a core select
                if(m_rackChild)
                    return;
                // The editor also loads the first bank, as when the core is picked by hand.
                if(auto* editor = dynamic_cast<RetroEditor*>(getActiveEditor()))
                    editor->selectCoreFromMidi(type);
                else if(type != m_synthType)
                    setSynthType(type, {});
            },
            [this](const int native, const int value)
            {
                if(m_paramPool)
                    m_paramPool->sendNative(native, value);
            });
#endif

        // Seed the ROM search path with the shared data folder so all loaders
        // can find firmware files placed there.
        ensureDataDirectory(juce::File(getDataFolder() + "ROM/"));
        addRomSearchPath(getDataFolder() + "ROM/");
        // 88emu identifies its ROM sets by content, so its folder is searched recursively.
        // Registered here, not in SynthFactory, because isRomValid() runs before any device exists.
        ensureDataDirectory(juce::File(getDataFolder() + "88emu/"));
        addRomSearchPath(getDataFolder() + "88emu/", true);

        // Pre-initialize m_plugin with a silent DummyDevice so that prepareToPlay
        // never triggers getPlugin()'s lazy-init, which would call createDevice(),
        // throw for SynthType::None, and show a "firmware missing" dialog on startup.
        // We set m_synthType to a non-None sentinel temporarily so createDevice()
        // doesn't throw, then install the DummyDevice ourselves.
        m_device.reset(new pluginLib::DummyDevice({}));
        m_plugin.reset(new synthLib::Plugin(m_device.get(), {}));

        loadEditorSizeFromSettings();
        m_trackerStopAtEnd = readSettingsBool("trackerStopAtEnd", false);
        m_trackerShuffle   = readSettingsBool("trackerShuffle", false);
        m_trackerWaitPatternEnd = readSettingsBool("trackerWaitPatternEnd", true);
        m_midiStopAtEnd    = readSettingsBool("midiStopAtEnd", false);
        m_midiShuffle      = readSettingsBool("midiShuffle", false);
        // JUCE's standalone player keeps a playhead the processor already has
        if(wrapperType == wrapperType_Standalone)
        {
            m_transport = std::make_unique<StandaloneTransport>();
            m_transport->setBpm(readSettingsDouble("standaloneBpm", 120.0));
            setPlayHead(m_transport.get());
        }
        m_coreAsync = std::make_unique<CoreAsync>(*this);
    }

    HeadlessProcessor::~HeadlessProcessor()
    {
#ifdef RETRO_FREEZE
        stopFreezeThread();
#endif
#ifdef CUSTOM
        m_rackAlive.reset();
        if(m_rackHost)
            m_rackHost->removeAllRacks();
#endif
        m_playlistTimer.reset();
        m_coreAsync.reset();

        // Must join before any member is destroyed: ~thread on a joinable
        // thread calls std::terminate.
        m_shuttingDown.store(true);
        joinBootThread();

        // A render in flight holds the device, so it has to finish before anything below.
        m_renderCancel.store(true);
        if(m_renderThread && m_renderThread->joinable())
            m_renderThread->join();

        bool ownsSettings = true;
#ifdef CUSTOM
        ownsSettings = !m_rackChild;
#endif
#ifdef RETRO_FREEZE
        ownsSettings = ownsSettings && !m_freezeClone;
#endif
        if(ownsSettings && m_savedEditorWidth > 0 && m_savedEditorHeight > 0)
            saveEditorSizeToSettings(m_savedEditorWidth, m_savedEditorHeight);

        suspendCore(true);
        suspendProcessing(true);

        // the hosted plugin's parameters still have the pool as a listener
        if(m_paramPool)
            m_paramPool->bindHosted(nullptr);
    }

    // ── Synth hot-swap ────────────────────────────────────────────────────────

    void HeadlessProcessor::setSynthType(SynthType type, const std::string& romPath, const bool keepDevice)
    {
#ifdef RETRO_FREEZE
        dropFrozen();
#endif
        if(type != SynthType::None && isEditorOnlySaved(type))
        {
            setSynthTypeEditorOnly(type);
            return;
        }
        // before the fields change: processBlock reads them (a rack child renders on a worker)
        suspendCore(true);
        m_editorOnly  = false;
        m_synthType   = type;
        m_romPath     = romPath;
        m_deviceError = synthLib::DeviceError::None;
        if(!keepDevice)
        {
            m_deviceBooted = false;
            m_pendingResend.store(false);
            m_resendBlocksRemaining = 0;
        }

        // Clear preset state so the editor sees a clean slate for the new synth.
        // Without this, m_sysexFilePath etc. still hold the previous synth's values,
        // causing updateStatus() to skip prog/bank combo resets.
        m_sysexFilePath.clear();
        m_patchName.clear();
        m_sysexData.clear();
        m_bankMessages.clear();
        m_programNames.clear();
        m_currentProgram = 0;
        m_bankStride     = 1;

        if(m_paramPool)
            m_paramPool->setCore(type);
#ifdef CUSTOM
        if(m_midiInParser)
        {
            m_midiInParser->setCore(type);
            m_board->setMap(m_midiInParser->currentMap());
            m_boardPartsActive = false;
            boardPartsChanged();
            if(m_paramPool)
                board::applySlotLinks(type, *m_board, *m_paramPool);
        }
#endif

        if(type == SynthType::None)
        {
            // Swap in a silent DummyDevice directly — rebootDevice() would show an
            // error dialog when createDevice() throws for None, leaving the old device running.
            auto* dummy = new pluginLib::DummyDevice({});
            getPlugin().setDevice(dummy);
            (void)m_device.release();
            m_device.reset(dummy);
        }
        else
        {
            if(!keepDevice && !rebootDevice())
                m_deviceError = synthLib::DeviceError::FirmwareMissing;

            if(m_deviceError == synthLib::DeviceError::None)
            {
                // Extract factory presets from the ROM into .syx files so they appear
                // in the bank combo. Files are only written if they don't already exist.
                if(type == SynthType::JE8086)
                    extractRomPresets(getSynthDataFolder(SynthType::JE8086));
                else if(type == SynthType::VirusABC)
                    extractVirusRomPresets(getSynthDataFolder(SynthType::VirusABC),
                                          virusLib::DeviceModel::ABC);
                else if(type == SynthType::VirusTI)
                    extractVirusRomPresets(getSynthDataFolder(SynthType::VirusTI),
                                          virusLib::DeviceModel::TI);
                else if(type == SynthType::OPL3)
                    juce::File(getSynthDataFolder(SynthType::OPL3)).createDirectory();
                else if(type == SynthType::Emu88)
                    restoreEmu88Parts(getEmu88Part());
                else if(type == SynthType::Trackermeister)
                    reloadTrackerModule();
                else if(type == SynthType::SID)
                    juce::File(getSynthDataFolder(SynthType::SID)).createDirectory();
                else if(type == SynthType::Matrix)
                {
                    applyMatrixLfoSync();
                    // the firmware only ever runs here, in the background, to write the ROM banks
                    matrixLib::RomBankGenerator::startOnce(getSynthDataFolder(SynthType::Matrix));
                }
                else if(type == SynthType::DX7)
                {
                    // a kept engine starts over like a new instance: CC7/11, pedals, held keys, functions
                    if(auto* dx = dynamic_cast<dx7Emu::Device*>(m_device.get()); dx && keepDevice)
                        dx->resetPerformance();
                    applyDx7Controllers(m_device.get());
                }
                else if(type == SynthType::Ayumi)
                {
                    // Two banks: Factory (read-only presets) and User (imports).
                    // Keeping imports out of Factory means Factory's MIDI Program
                    // Change numbers never shift.
                    const juce::File root(getSynthDataFolder(SynthType::Ayumi));
                    root.createDirectory();
                    root.getChildFile("Factory").createDirectory();
                    root.getChildFile("User").createDirectory();
                }
                else if(type == SynthType::OpenB3)
                {
                    // Factory holds the built-in presets, User the saved and imported ones
                    const juce::File root(getSynthDataFolder(SynthType::OpenB3));
                    openB3Lib::Device::writeFactoryPresets(root.getChildFile("Factory").getFullPathName().toStdString());
                    root.getChildFile("User").createDirectory();
                }
#ifdef CUSTOM
                else if(isHostedCore(type))
                {
                    if(auto* dev = getHostedDevice(); dev && m_paramPool)
                        m_paramPool->bindHosted(&dev->getPlugin(), type);
                    m_nordic2Links.clear();
                    pollHostedPreset();
                    // Nordic keeps its last edit buffer while showing Internal: a new core plays the shown program
                    if(!keepDevice && m_hostedBank >= 0)
                        selectHostedPreset(m_hostedBank, std::max(0, m_currentProgram));
                }
#endif
            }
        }

        setLatencyBlocks(latencyBlocksFor(type));
#ifdef CUSTOM
        refreshFxLatency();
#endif

        suspendCore(false);
        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
    }

    void HeadlessProcessor::joinBootThread()
    {
        if(m_bootThread && m_bootThread->joinable())
            m_bootThread->join();
        m_bootThread.reset();
    }

    // Cores that render synchronously need no extra latency block. Shared by both boot paths
    // so a core reports the same latency however it was selected.
    void HeadlessProcessor::setSynthTypeEditorOnly(const SynthType type)
    {
        joinBootThread();
        // the None core's silent device stays in place of the sound engine
        setSynthType(SynthType::None);
        m_synthType = type;
        if(m_paramPool)
            m_paramPool->setCore(type);
#ifdef CUSTOM
        if(m_midiInParser)
        {
            m_midiInParser->setCore(type);
            m_board->setMap(m_midiInParser->currentMap());
            m_boardPartsActive = false;
            boardPartsChanged();
            if(m_paramPool)
                board::applySlotLinks(type, *m_board, *m_paramPool);
        }
#endif
        m_editorOnly = true;
        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
    }

    static juce::String editorOnlyKey(const SynthType type)
    {
        return ("editorOnly_" + juce::String(synthFolderName(type))).replaceCharacter(' ', '_');
    }

    bool HeadlessProcessor::isEditorOnlySaved(const SynthType type)
    {
        return type != SynthType::None && readSettingsBool(editorOnlyKey(type).toRawUTF8(), false);
    }

    void HeadlessProcessor::setEditorOnlySaved(const SynthType type, const bool enabled)
    {
        writeSettingsBool(editorOnlyKey(type).toRawUTF8(), enabled);
    }

    bool HeadlessProcessor::readSettingFlag(const char* name, const bool fallback)
    {
        return readSettingsBool(name, fallback);
    }

    void HeadlessProcessor::writeSettingFlag(const char* name, const bool value)
    {
        writeSettingsBool(name, value);
    }

    void HeadlessProcessor::setMidiOutCore(const bool enabled, const bool save)
    {
        // what the emulated core sends (SysEx dumps, parameter echoes) also goes to the host
        getMidiRoutingMatrix().setEnabled(synthLib::MidiEventSource::Device, synthLib::MidiEventSource::Host,
                                          synthLib::MidiRoutingMatrix::EventType::All, enabled);
        m_midiOutCore = enabled;
        if(save)
            writeSettingsBool("midiOutCoreOutput", enabled);
#ifdef CUSTOM
        if(m_rackHost && !m_rackChild)
            for(int i = 1; i < m_rackHost->getNumRacks(); ++i)
                if(auto* child = m_rackHost->getRack(i))
                    child->setMidiOutCore(enabled, false);
#endif
    }

    int HeadlessProcessor::latencyBlocksFor(const SynthType type)
    {
        if(isHostedCore(type))
            return 0;
        switch(type)
        {
        case SynthType::JE8086: case SynthType::AkaiS1000: case SynthType::OpenWurli:
        case SynthType::OPL3: case SynthType::SID: case SynthType::Ayumi:
        case SynthType::Trackermeister: case SynthType::Matrix: case SynthType::OpenB3:
        case SynthType::CA72: case SynthType::NordLead1: case SynthType::OBXd: case SynthType::None:
            return 0;
        default:
            return 1;
        }
    }

    void HeadlessProcessor::setSynthTypeAsync(SynthType type, const std::string& romPath,
                                              std::function<void()> onComplete)
    {
#ifdef RETRO_FREEZE
        dropFrozen();
#endif
        // Wait for any previous async boot to finish.
        joinBootThread();

        // A hosted VST3 is created and destroyed on the message thread, and loads fast
        // enough not to need the boot thread.
        if(type == SynthType::None || isHostedCore(type) || isEditorOnlySaved(type))
        {
            // SynthType::None is instant — no need for a background thread.
            setSynthType(type, romPath);
            if(onComplete)
                onComplete();
            return;
        }

        // ── Prepare state on the calling (GUI) thread ────────────────────────
        // before the fields change, as in setSynthType
        suspendCore(true);
        const bool wasHosted = isHostedCore(m_synthType) && !m_editorOnly;
        m_isBooting.store(true);
        m_synthType   = type;
        m_romPath     = romPath;
        m_deviceError = synthLib::DeviceError::None;
        m_deviceBooted = false;
        m_pendingResend.store(false);
        m_resendBlocksRemaining = 0;

        m_sysexFilePath.clear();
        m_patchName.clear();
        m_sysexData.clear();
        m_bankMessages.clear();
        m_programNames.clear();
        m_currentProgram = 0;
        m_bankStride     = 1;

        if(m_paramPool)
            m_paramPool->setCore(type);
#ifdef CUSTOM
        if(m_midiInParser)
        {
            m_midiInParser->setCore(type);
            m_board->setMap(m_midiInParser->currentMap());
            m_boardPartsActive = false;
            boardPartsChanged();
            if(m_paramPool)
                board::applySlotLinks(type, *m_board, *m_paramPool);
        }
#endif

        // Detach the old device from Plugin without deleting it — device destructors
        // join DSP threads which can block for a long time. We'll delete on the boot thread.
        getPlugin().releaseDevice();
        std::unique_ptr<synthLib::Device> oldDevice(m_device.release());
        if(wasHosted)
            oldDevice.reset();

        // Install a DummyDevice so the audio callback has something safe while booting.
        auto* dummy = new pluginLib::DummyDevice({});
        getPlugin().setDevice(dummy);
        m_device.reset(dummy);

        suspendCore(false);

        // Delete old device on a fire-and-forget thread — its DSP thread join
        // can block for a long time and must not delay the new device boot.
        auto oldDeviceReady = std::make_shared<std::atomic<bool>>(false);
        if(oldDevice)
        {
            std::thread([dev = std::move(oldDevice), ready = oldDeviceReady]() mutable {
                fprintf(stderr, "[Boot] destroying old device...\n");
                dev.reset();
                fprintf(stderr, "[Boot] old device destroyed\n");
                ready->store(true);
            }).detach();
        }
        else
        {
            oldDeviceReady->store(true);
        }

        // ── Boot on a background thread ──────────────────────────────────────
        m_bootThread = std::make_unique<std::thread>([this, type, romPath,
                                                      oldDeviceReady,
                                                      onComplete = std::move(onComplete)]()
        {
            // Wait for old device destruction to finish before allocating new
            // DSP resources — MemoryBuffer temp files must not overlap.
            // Timeout after 5 seconds to avoid hanging if the old DSP thread is stuck.
            for(int i = 0; i < 500 && !oldDeviceReady->load() && !m_shuttingDown.load(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if(m_shuttingDown.load())
                return;
            if(!oldDeviceReady->load())
                fprintf(stderr, "[Boot] WARNING: old device destruction timed out, proceeding anyway\n");

            fprintf(stderr, "[Boot] async: suspendCore(true)\n");
            suspendCore(true);

            fprintf(stderr, "[Boot] async: rebootDevice for type %d\n", static_cast<int>(type));
            bool ok = rebootDevice();
            fprintf(stderr, "[Boot] async: rebootDevice returned %d\n", ok);

            // Set latency blocks AFTER rebootDevice so the new device's
            // samplerate is used for the latency calculation.
            setLatencyBlocks(latencyBlocksFor(type));
            // drops the FX chain's share even when the block count is unchanged
            updateLatencySamples();
            if(!ok)
                m_deviceError = synthLib::DeviceError::FirmwareMissing;

            if(m_deviceError == synthLib::DeviceError::None)
            {
                fprintf(stderr, "[Boot] async: extracting presets\n");
                if(type == SynthType::JE8086)
                    extractRomPresets(getSynthDataFolder(SynthType::JE8086));
                else if(type == SynthType::VirusABC)
                    extractVirusRomPresets(getSynthDataFolder(SynthType::VirusABC),
                                          virusLib::DeviceModel::ABC);
                else if(type == SynthType::VirusTI)
                    extractVirusRomPresets(getSynthDataFolder(SynthType::VirusTI),
                                          virusLib::DeviceModel::TI);
                else if(type == SynthType::OPL3)
                    juce::File(getSynthDataFolder(SynthType::OPL3)).createDirectory();
                else if(type == SynthType::Emu88)
                    restoreEmu88Parts(getEmu88Part());
                else if(type == SynthType::Trackermeister)
                    reloadTrackerModule();
                else if(type == SynthType::SID)
                    juce::File(getSynthDataFolder(SynthType::SID)).createDirectory();
                else if(type == SynthType::Matrix)
                {
                    applyMatrixLfoSync();
                    // the firmware only ever runs here, in the background, to write the ROM banks
                    matrixLib::RomBankGenerator::startOnce(getSynthDataFolder(SynthType::Matrix));
                }
                else if(type == SynthType::Ayumi)
                {
                    // Two banks: Factory (read-only presets) and User (imports).
                    // Keeping imports out of Factory means Factory's MIDI Program
                    // Change numbers never shift.
                    const juce::File root(getSynthDataFolder(SynthType::Ayumi));
                    root.createDirectory();
                    root.getChildFile("Factory").createDirectory();
                    root.getChildFile("User").createDirectory();
                }
                else if(type == SynthType::OpenB3)
                {
                    // Factory holds the built-in presets, User the saved and imported ones
                    const juce::File root(getSynthDataFolder(SynthType::OpenB3));
                    openB3Lib::Device::writeFactoryPresets(root.getChildFile("Factory").getFullPathName().toStdString());
                    root.getChildFile("User").createDirectory();
                }
            }

            fprintf(stderr, "[Boot] async: suspendCore(false)\n");
            suspendCore(false);
            m_isBooting.store(false);

            // Skip the callback during shutdown: it would run after `this` is gone.
            if(m_shuttingDown.load())
                return;

            // Notify the message thread that boot is complete.
            juce::MessageManager::callAsync([this, onComplete]()
            {
                applyStandaloneBufferSize();
                updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
                if(onComplete)
                    onComplete();
            });
        });
    }

    void HeadlessProcessor::applyStandaloneBufferSize()
    {
#if JucePlugin_Build_Standalone && JUCE_IOS
        if(wrapperType != wrapperType_Standalone)
            return;
#  ifdef CUSTOM
        if(m_rackChild)
            return;
#  endif

        const auto type = m_synthType;
        juce::MessageManager::callAsync([type]()
        {
            auto* holder = juce::StandalonePluginHolder::getInstance();
            if(!holder)
                return;
            auto& dm = holder->deviceManager;
            auto* dev = dm.getCurrentAudioDevice();
            if(!dev)
                return;

            auto setup = dm.getAudioDeviceSetup();
            const int target = isJitCore(type) ? std::max(512, setup.bufferSize) : dev->getDefaultBufferSize();
            if(setup.bufferSize == target)
                return;

            setup.bufferSize = target;
            dm.setAudioDeviceSetup(setup, true);
            fprintf(stderr, "[iOS] Standalone buffer size set to %d (actual %d)\n", target, dev->getCurrentBufferSizeSamples());
        });
#endif
    }

    // ── Patch name extraction ─────────────────────────────────────────────────

    static std::string extractPatchName(SynthType type, const synthLib::SysexBuffer& msg)
    {
        auto readAscii = [](const synthLib::SysexBuffer& buf, size_t offset, size_t len) -> std::string
        {
            if(buf.size() < offset + len) return {};
            std::string name(reinterpret_cast<const char*>(buf.data() + offset), len);
            // Trim trailing spaces and nulls
            const auto end = name.find_last_not_of(" \x00");
            return (end == std::string::npos) ? std::string{} : name.substr(0, end + 1);
        };

        switch(type)
        {
        case SynthType::NordN2X:
            return n2x::State::extractPatchName(msg);

        case SynthType::MicroQ:
            return readAscii(msg, mqLib::mq::g_singleNameOffset, mqLib::mq::g_singleNameLength);

        case SynthType::XT:
            if(msg.size() >= xt::mw2::g_singleNamePosition + xt::mw2::g_singleNameLength)
                return readAscii(msg, xt::mw2::g_singleNamePosition, xt::mw2::g_singleNameLength);
            return readAscii(msg, xt::Mw1::g_singleNamePosition, xt::Mw1::g_singleNameLength);

        case SynthType::JE8086:
        {
            const auto name = jeLib::State::getName(msg);
            return name ? *name : std::string{};
        }

        case SynthType::VirusABC:
        case SynthType::VirusTI:
            return readAscii(msg, 9 + 240, 10);

        case SynthType::DX7:
            return dx7Emu::Device::extractPatchName(msg.data(), msg.size());

        case SynthType::Matrix:
            return matrixLib::patch::getName(msg);

        default:
            return {};
        }
    }

    // ── Preset loading ────────────────────────────────────────────────────────

    bool HeadlessProcessor::loadPreset(const std::vector<uint8_t>& sysexData,
                                       const std::string& sourcePath,
                                       const std::string& patchName,
                                       int programIndex)
    {
        if(!getPlugin().isValid())
            return false;

        // Split the raw bytes into individual SysEx messages.
        // A bank .syx contains one message per patch; a single-patch .syx has exactly one.
        synthLib::SysexBufferList messages;
        const synthLib::SysexBuffer sysexBuf(sysexData.begin(), sysexData.end());
        synthLib::MidiToSysex::extractSysexFromData(messages, sysexBuf);

        if(messages.empty())
            return false;

        m_bankMessages = std::move(messages);
        m_sysexData    = sysexData;
        m_patchName    = patchName;

        // DX7 bulk voice dump: single 4104-byte sysex containing 32 packed voices (128 bytes each).
        // Split into 32 entries so the program browser shows individual voices.
        // Each entry stores the raw packed voice data (128 bytes) for name extraction.
        // The original bulk dump is kept in m_sysexData for sending to the device.
        if(m_synthType == SynthType::DX7 && m_bankMessages.size() == 1)
        {
            const auto& bulk = m_bankMessages[0];
            if(bulk.size() == 4104 &&
               bulk[0] == 0xF0 && bulk[1] == 0x43 && bulk[3] == 0x09 &&
               bulk[4] == 0x20 && bulk[5] == 0x00)
            {
                synthLib::SysexBufferList voiceEntries;
                voiceEntries.reserve(32);
                for(int v = 0; v < 32; v++)
                {
                    // Each packed voice is 128 bytes starting at offset 6 in the sysex
                    synthLib::SysexBuffer voice(bulk.begin() + 6 + v * 128,
                                                bulk.begin() + 6 + (v + 1) * 128);
                    voiceEntries.push_back(std::move(voice));
                }
                m_bankMessages = std::move(voiceEntries);
            }
        }

        // Detect JE-8086 UserPerformance banks: Roland DT1 (0x41 … 0x12), area 0x03.
        // Each performance is split across several sub-messages (PerformanceCommon,
        // VoiceModulator, PartUpper/Lower, PatchUpper/Lower …) that share the same
        // slot byte at position [7].  Count consecutive messages with the same [7] to
        // get the stride so getProgramCount() returns the number of performances.
        m_bankStride = 1;
        if(!m_bankMessages.empty())
        {
            const auto& first = m_bankMessages[0];
            if(first.size() >= 7 &&
               first[1] == 0x41 && first[3] == 0x00 && first[4] == 0x06 &&
               first[5] == 0x12 && first[6] == 0x03)
            {
                const uint8_t firstSlot = first[7];
                int stride = 1;
                while(stride < static_cast<int>(m_bankMessages.size()))
                {
                    const auto& m = m_bankMessages[static_cast<size_t>(stride)];
                    if(m.size() >= 8 && m[7] == firstSlot)
                        ++stride;
                    else
                        break;
                }
                m_bankStride = stride;
            }
        }

        const int progCount = getProgramCount();
        m_currentProgram = std::max(0, std::min(programIndex, progCount - 1));

        // Pre-extract all program names so the editor can populate the full combo list.
        m_programNames.resize(static_cast<size_t>(progCount));
        for(int i = 0; i < progCount; ++i)
        {
            const auto& msg = m_bankMessages[static_cast<size_t>(i * m_bankStride)];
            m_programNames[static_cast<size_t>(i)] = extractPatchName(m_synthType, msg);
        }

        if(!sourcePath.empty())
        {
            const juce::File srcFile(sourcePath);
            const juce::File dataDir(getSynthDataFolder(m_synthType));
            if(srcFile.isAChildOf(dataDir) || srcFile == dataDir)
                m_sysexFilePath = sourcePath;  // already in data folder, use as-is
            else
            {
                const std::string dest = copySysexToDataFolder(sourcePath);
                m_sysexFilePath = dest.empty() ? sourcePath : dest;
            }
        }

        // Send only the selected program, not the entire bank dump.
        if(m_paramPool)
            m_paramPool->clearTouched();
        clearBoardEdits();
        sendBankMessage(m_currentProgram);
        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails()
                              .withNonParameterStateChanged(true)
                              .withProgramChanged(true));
        return true;
    }

    void HeadlessProcessor::syncParamsToProgram(const int index)
    {
        const int rawStart = index * m_bankStride;
        if(rawStart < 0 || rawStart >= static_cast<int>(m_bankMessages.size()))
            return;

        if(m_paramPool)
        {
            const auto end = std::min(rawStart + std::max(1, m_bankStride), static_cast<int>(m_bankMessages.size()));
            // host slots follow the first part only
            const int part = juce::jmax(0, m_boardLoadPart.load());
            if(part == 0)
                m_paramPool->syncFromPatch(synthLib::SysexBufferList(m_bankMessages.begin() + rawStart,
                                                                     m_bankMessages.begin() + end));
#ifdef CUSTOM
            // The deferred resend calls this from the audio thread; the board lives on the message thread.
            std::vector<std::vector<uint8_t>> patch(m_bankMessages.begin() + rawStart, m_bankMessages.begin() + end);
            if(juce::MessageManager::existsAndIsCurrentThread())
                m_board->applyDump(patch, part);
            else
                juce::MessageManager::callAsync([this, part, patch = std::move(patch)] { m_board->applyDump(patch, part); });
#endif
        }
    }

    void HeadlessProcessor::boardPartsChanged()
    {
#ifdef CUSTOM
        // Virus Multi: programs load into the part the board shows, host slots edit part 1
        const auto* map = m_board->map();
        const bool multi = map && map->parts().modeParam >= 0 && m_board->partsActive();
        m_boardLoadPart = multi ? m_board->part() : -1;
        if(m_paramPool)
            m_paramPool->setVirusPart(multi ? 0 : 0x40);
        if(multi == m_boardPartsActive)
            return;
        m_boardPartsActive = multi;
        // the mode switch starts from the patch playing, now in part 1 or back in Single mode
        juce::MessageManager::callAsync([this]
        {
            const int keep = m_board->part();
            m_board->setPart(0);
            if(m_currentProgram >= 0 && m_currentProgram < getProgramCount())
                sendBankMessage(m_currentProgram);
            m_board->resendEdits();
            m_board->setPart(keep);
        });
#endif
    }

    void HeadlessProcessor::clearBoardEdits()
    {
#ifdef CUSTOM
        if(juce::MessageManager::existsAndIsCurrentThread())
            m_board->clearEdits();
        else
            juce::MessageManager::callAsync([this] { m_board->clearEdits(); });
#endif
    }

    void HeadlessProcessor::sendBankMessage(int index)
    {
        const int rawStart = index * m_bankStride;

        if(rawStart < 0 || rawStart >= static_cast<int>(m_bankMessages.size()))
            return;

        // Use pre-extracted name from m_programNames (populated in loadPreset)
        if(index >= 0 && index < static_cast<int>(m_programNames.size()))
            m_patchName = m_programNames[static_cast<size_t>(index)];

        syncParamsToProgram(index);

        // If prepareToPlay has not been called yet (AU XPC: UI fires before the audio
        // engine starts), don't push into the DSP — the device is not ready to process
        // MIDI and will crash. Arm the deferred-resend mechanism instead; it replays
        // once the first audio block arrives.
        if(getHostSamplerate() == 0.0f)
        {
            // Standalone: prepareToPlay hasn't been called yet.  Schedule a
            // resend once the message loop returns — by that time the audio
            // engine will be running and the samplerate will be set.
            const int prog = index;
            juce::MessageManager::callAsync([this, prog]()
            {
                if(m_currentProgram < 0 || m_currentProgram >= getProgramCount())
                    return;
                sendBankMessage(prog);
                // edits restored from the session go on top of the patch once it really plays
                if(getHostSamplerate() == 0.0f)
                    return;
                if(m_paramPool)
                    m_paramPool->resendTouched();
#ifdef CUSTOM
                m_board->resendEdits();
#endif
            });
            return;
        }

        // DX7 bulk voice dump: m_bankMessages contains 32 x 128-byte packed voice entries
        // (split from the original 4104-byte bulk dump in loadPreset).
        // Send the original bulk dump sysex to load all 32 voices into the DX7,
        // then a MIDI program change to select the specific voice.
        if(m_synthType == SynthType::DX7 && m_bankMessages.size() == 32 &&
           m_sysexData.size() >= 4104)
        {
            // Re-send original bulk dump from m_sysexData
            synthLib::SMidiEvent bulkEv(synthLib::MidiEventSource::Editor);
            bulkEv.sysex.assign(m_sysexData.begin(), m_sysexData.begin() + 4104);
            getPlugin().addMidiEvent(bulkEv);

            synthLib::SMidiEvent pc(synthLib::MidiEventSource::Editor,
                0xC0, static_cast<uint8_t>(index & 0x1f), 0x00);
            getPlugin().addMidiEvent(pc);

            if(!m_deviceBooted && !m_pendingResend.load())
            {
                m_resendBlocksRemaining = 100;
                m_pendingResend.store(true);
            }
            return;
        }

        synthLib::SMidiEvent ev(synthLib::MidiEventSource::Editor);
        ev.sysex = m_bankMessages[static_cast<size_t>(rawStart)];

        // Matrix single patch (F0 10 06 01 nn ...) stores into slot nn of the current bank and
        // is dropped for the ROM banks; opcode 0D loads it into the edit buffer so it plays.
        if(m_synthType == SynthType::Matrix)
            matrixLib::patch::toEditBuffer(ev.sysex);

        // n2x single dump: F0 33 <device> 04 <bank> <prog> ...
        // Bank dumps (bank != 0x00) target stored slots — the synth stores them
        // but doesn't play them. Redirect to the edit buffer (bank=0x00, part=0x00)
        // so the patch becomes active immediately, same as n2xController::activatePatch.
        //
        // Sysex layout (0-based from F0):
        //   [0]=F0  [1]=0x33(Clavia)  [2]=device  [3]=0x04(N2X)
        //   [4]=msgType(bank)  [5]=msgSpec(program slot)
        //
        // Single dump banks: 0x00=EditBuffer, 0x01-0x04=BankA-D
        // We detect: manufacturer=0x33, model=0x04, msgType in 0x01..0x04 (bank single)
        if(ev.sysex.size() >= 6 &&
           ev.sysex[1] == 0x33 && ev.sysex[3] == 0x04 &&
           ev.sysex[4] >= 0x01 && ev.sysex[4] <= 0x04)
        {
            ev.sysex[2] = 0x0f; // DefaultDeviceId
            ev.sysex[4] = 0x00; // SingleDumpBankEditBuffer
            ev.sysex[5] = 0x00; // part 0 (edit buffer slot)
        }

        // n2x performance dumps of banks A-D (31-34): n2x::State only takes the edit buffer (30)
        if(m_synthType == SynthType::NordN2X && n2x::State::isMultiDump(ev.sysex) &&
           ev.sysex[4] >= n2x::MultiDumpBankA && ev.sysex[4] < n2x::MultiDumpBankA + n2x::g_multiBankCount)
        {
            ev.sysex[2] = n2x::DefaultDeviceId;
            ev.sysex[4] = n2x::MultiDumpBankEditBuffer;
            ev.sysex[5] = 0x00;
        }

        // Virus ABC/TI single dump: F0 00 20 33 <product> <deviceId> 0x10 <bank> <prog> ...
        // DUMP_SINGLE (0x10) with bank != 0x00 (EditBuffer) stores into RAM bank but
        // does NOT send to the DSP — the patch is silently ignored. Redirect to
        // EditBuffer (bank=0x00) + SINGLE part (0x40) so it plays immediately.
        //
        // Sysex layout (0-based from F0):
        //   [0]=F0  [1]=0x00  [2]=0x20  [3]=0x33 (Access manufacturer)
        //   [4]=product  [5]=deviceId  [6]=cmd(0x10=DUMP_SINGLE)
        //   [7]=bank  [8]=program
        //
        // Bank values: 0x00=EditBuffer, 0x01=BankA, 0x02=BankB, ...
        // SINGLE part = 0x40 (single-mode edit buffer slot)
        if(ev.sysex.size() >= 9 &&
           ev.sysex[1] == 0x00 && ev.sysex[2] == 0x20 && ev.sysex[3] == 0x33 &&
           ev.sysex[6] == 0x10 && ev.sysex[7] != 0x00)
        {
            ev.sysex[7] = 0x00; // EditBuffer
            const int part = m_boardLoadPart.load();
            ev.sysex[8] = part >= 0 ? static_cast<uint8_t>(part) : uint8_t(0x40); // SINGLE or the Multi part
        }

        // Waldorf XT single dump: F0 3E <machine> <devId> 10 <bank> <prog> ...
        // SingleDump (0x10) to BankA (0x00) or BankB (0x01) stores to RAM but doesn't
        // activate the sound. Redirect to SingleEditBufferSingleMode (0x20) so the
        // patch plays immediately.
        //
        // Sysex layout (0-based from F0):
        //   [0]=F0  [1]=0x3E(Waldorf)  [2]=machine  [3]=deviceId
        //   [4]=command(0x10=SingleDump)  [5]=bank  [6]=program
        //
        // Bank values: 0x00=BankA, 0x01=BankB, 0x20=SingleEditBufferSingleMode,
        // 0x30=SingleEditBufferMultiMode (program = instrument)
        if(ev.sysex.size() >= 7 &&
           ev.sysex[1] == 0x3e && ev.sysex[2] == 0x0e &&
           ev.sysex[4] == 0x10 &&
           (ev.sysex[5] == 0x00 || ev.sysex[5] == 0x01))
        {
            const int part = m_boardLoadPart.load();
            ev.sysex[5] = part >= 0 ? 0x30 : 0x20;
            ev.sysex[6] = part >= 0 ? static_cast<uint8_t>(part) : uint8_t(0x00);
        }

        // JE-8086 UserPatch dump: area 0x02 stores the patch to a user slot.
        // The sysex address bytes [7][8][9] already encode the exact target slot.
        // We send the sysex as-is so the firmware stores it, then send a Program Change
        // matching that slot number so the firmware selects and plays it immediately.
        // Roland sysex layout: F0 41 <dev> 00 06 12 <a0> <a1> <a2> <a3> <data> <cs> F7
        //   [6]=0x02 (UserPatch area), [7]=bank (0=A,1=B), [8]=slot*2, [9]=0x00
        if(m_bankStride == 1 &&
           ev.sysex.size() >= 10 &&
           ev.sysex[1] == 0x41 && ev.sysex[3] == 0x00 && ev.sysex[4] == 0x06 &&
           ev.sysex[5] == 0x12 && ev.sysex[6] == 0x02)
        {
            // The sysex already targets the correct UserPatch slot encoded in [7][8][9].
            // Keep the address unchanged so each patch lands in its own slot.
            // Derive the Program Change number from the slot address:
            //   [7]=0x00 (bank A, slots 0-63):  PC = [8] / 2
            //   [7]=0x01 (bank B, slots 64-127): PC = 64 + [8] / 2
            const uint8_t addrBank   = ev.sysex[7];
            const uint8_t addrOffset = ev.sysex[8];
            const int programNumber  = (addrBank == 0x00)
                ? static_cast<int>(addrOffset / 2)
                : 64 + static_cast<int>(addrOffset / 2);

            getPlugin().addMidiEvent(ev);

            // MIDI Program Change ch1 → selects the UserPatch slot we just wrote
            synthLib::SMidiEvent pc(synthLib::MidiEventSource::Editor,
                0xC0, // Program Change, channel 1
                static_cast<uint8_t>(programNumber & 0x7f),
                0x00);
            getPlugin().addMidiEvent(pc);

            if(!m_deviceBooted && !m_pendingResend.load())
            {
                m_resendBlocksRemaining = 100;
                m_pendingResend.store(true);
            }
            return;
        }

        // JE-8086 UserPerformance dump: each performance = m_bankStride sub-messages.
        // Area 0x03 = UserPerformance — stores to user slot but doesn't play.
        // For each sub-message: send original (to store), then a PerformanceTemp copy
        // (area 0x01) keeping the sub-area offset bytes [7..9] so each component
        // (PerformanceCommon, VoiceModulator, PartUpper, PatchUpper/Lower …) lands in
        // the right slot inside the temp performance buffer.
        // Roland checksum = (128 - (sum of addr+data bytes mod 128)) & 0x7F
        if(m_bankStride > 1)
        {
            // Helper: recalculate Roland checksum in-place
            const auto recomputeChecksum = [](synthLib::SysexBuffer& s)
            {
                const int csIdx = static_cast<int>(s.size()) - 2;
                uint8_t sum = 0;
                for(int i = 6; i < csIdx; ++i)
                    sum += s[static_cast<size_t>(i)];
                s[static_cast<size_t>(csIdx)] = (128 - (sum & 0x7f)) & 0x7f;
            };

            // Send each sub-component as a PerformanceTemp message (area 0x01).
            // addMidiEvent queues for the DSP via the rate limiter (21ms/msg per JP-8080 manual).
            // We also arm a deferred resend: the JE-8086 firmware ignores MIDI events during the
            // first ~0.14s of boot (now < 12776184 cycles), so if this is called at startup the
            // events are silently dropped.  processBlock resends once the DSP has warmed up.
            for(int s = 0; s < m_bankStride; ++s)
            {
                synthLib::SMidiEvent tmp(synthLib::MidiEventSource::Editor);
                tmp.sysex = m_bankMessages[static_cast<size_t>(rawStart + s)];
                tmp.sysex[6] = 0x01; // PerformanceTemp area
                tmp.sysex[7] = 0x00; // no slot in temp buffer; sub-component stays in [8]

                // Force MIDI channels to ch1 (Upper) and ch2 (Lower) so the emulator's
                // default MIDI input reaches the parts.  Part data layout: the MidiChannel
                // param is at offset 2 within the part block, which is sysex data byte [12]
                // (header=10 bytes + 2 bytes into part data).
                // PartUpper: [8]=0x10, PartLower: [8]=0x11
                if(tmp.sysex.size() >= 13 &&
                   (tmp.sysex[8] == 0x10 || tmp.sysex[8] == 0x11))
                {
                    tmp.sysex[12] = (tmp.sysex[8] == 0x10) ? 0x00 : 0x01;
                }

                recomputeChecksum(tmp.sysex);
                getPlugin().addMidiEvent(tmp);
            }
            // Schedule deferred resend ~0.5s after audio starts (44100/512 ≈ 86 blocks).
            // Only arm during boot delay; once booted, the performance loads immediately.
            if(!m_deviceBooted && !m_pendingResend.load())
            {
                m_resendBlocksRemaining = 100;
                m_pendingResend.store(true);
            }
            return;
        }

        getPlugin().addMidiEvent(ev);
    }

    bool HeadlessProcessor::selectProgram(int index)
    {
        if(index < 0 || index >= getProgramCount())
            return false;

        // The new patch is now the source of truth; drop stale slot edits.
        if(m_paramPool)
            m_paramPool->clearTouched();
        clearBoardEdits();

#ifdef CUSTOM
        if(isHostedCore(m_synthType))
            return selectHostedPreset(m_hostedBank, index);
#endif

        // Akai S1000: preset switching is handled by the SFZero subsound system,
        // not by sysex bank messages. Route to the correct selector.
        if(m_synthType == SynthType::AkaiS1000)
        {
            if(m_akaiIsoMode)
                return selectAkaiIsoPreset(index);
            else
                return selectSoundPreset(index);
        }

        if(m_synthType == SynthType::Emu88)
        {
            m_currentProgram = index;
            if(index < static_cast<int>(m_programNames.size()))
                m_patchName = m_programNames[static_cast<size_t>(index)];

            // The part's own bank, not 0: a GS variation lives in the bank, so forcing 0
            // here would drop the part back to its capital tone every time a tone is
            // picked. A drum part ignores the bank and reads the program as a kit number,
            // so only the program change is sent there; the tone list then names kits.
            const uint8_t ch = m_paramPool ? m_paramPool->getPartChannel() : 0;
            m_emu88PartPrograms[ch] = index;
            if(!isEmu88PartRhythm(ch))
            {
                const synthLib::SMidiEvent bankMsb(synthLib::MidiEventSource::Editor,
                    static_cast<uint8_t>(synthLib::M_CONTROLCHANGE | ch), 0,
                    static_cast<uint8_t>(m_emu88PartBankMsb[ch] & 0x7f));
                const synthLib::SMidiEvent bankLsb(synthLib::MidiEventSource::Editor,
                    static_cast<uint8_t>(synthLib::M_CONTROLCHANGE | ch), 32,
                    static_cast<uint8_t>(m_emu88PartBankLsb[ch] & 0x7f));
                addMidiEvent(bankMsb);
                addMidiEvent(bankLsb);
            }
            const synthLib::SMidiEvent pc(synthLib::MidiEventSource::Editor,
                static_cast<uint8_t>(synthLib::M_PROGRAMCHANGE | ch), static_cast<uint8_t>(index & 0x7f), 0);
            addMidiEvent(pc);
            return true;
        }

        m_currentProgram = index;

        // SID: route to the device's instrument selector; no sysex bank involved.
        if(m_synthType == SynthType::SID)
        {
            if(auto* dev = getSidDevice())
            {
                dev->selectInstrument(index + 1); // 1-based on the device side
                m_patchName = dev->getCurrentPatchName();
            }
        }
        else
        {
            sendBankMessage(index);
        }

        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
        return true;
    }

    // ── JP-8000 .pfm (Performance Manager) to sysex conversion ─────────────
    // .pfm layout: 128-byte header ("JP-8000 USER PERFORMANCE0001…")
    //              + 64 performances × 528 bytes each.
    // Each 528-byte performance block (already 7-bit sysex-encoded):
    //   [0..35]    PerformanceCommon (36 bytes, incl. 16-byte name)
    //   [36..42]   PartUpper  (7 bytes = Part::DataLengthKeyboard)
    //   [43..49]   PartLower  (7 bytes)
    //   [50..288]  PatchUpper (239 bytes = Patch::DataLengthKeyboard, incl. 16-byte name)
    //   [289..527] PatchLower (239 bytes)
    // We wrap each sub-block with a Roland DT1 sysex header so the result is
    // identical to the ROM-extracted performance .syx files.

    static bool convertPfmToSysex(const std::vector<uint8_t>& pfmData,
                                  std::vector<uint8_t>& sysexOut)
    {
        constexpr size_t kHeaderSize = 128;
        constexpr size_t kPerfSize   = 528;
        constexpr size_t kPerfCount  = 64;

        if(pfmData.size() < kHeaderSize + kPerfCount * kPerfSize)
            return false;

        // Verify it looks like a JP-8000 .pfm
        if(pfmData.size() < 8 || std::memcmp(pfmData.data(), "JP-8000 ", 8) != 0)
            return false;

        // Sub-block sizes (keyboard model, matching DataLengthKeyboard values)
        constexpr size_t kPerfCommonSize = 36;  // PerformanceCommon::DataLengthKeyboard
        constexpr size_t kPartSize       =  7;  // Part::DataLengthKeyboard
        constexpr size_t kPatchSize      = 239; // Patch::DataLengthKeyboard

        sysexOut.clear();
        sysexOut.reserve(kPerfCount * 5 * 256); // rough estimate

        for(size_t p = 0; p < kPerfCount; ++p)
        {
            const uint8_t* perf = pfmData.data() + kHeaderSize + p * kPerfSize;

            // Base address for UserPerformance slot p
            const uint32_t addrBase = static_cast<uint32_t>(jeLib::AddressArea::UserPerformance)
                | (static_cast<uint32_t>(jeLib::UserPerformanceArea::UserPerformance01)
                   + static_cast<uint32_t>(jeLib::UserPerformanceArea::BlockSize)
                     * static_cast<uint32_t>(p));

            struct Block {
                uint32_t addressOffset; // OR'd with addrBase
                const uint8_t* data;
                size_t size;
            };

            const Block blocks[] = {
                { 0,                                                               perf,       kPerfCommonSize },
                { static_cast<uint32_t>(jeLib::PerformanceData::PartUpper),         perf + 36,  kPartSize       },
                { static_cast<uint32_t>(jeLib::PerformanceData::PartLower),         perf + 43,  kPartSize       },
                { static_cast<uint32_t>(jeLib::PerformanceData::PatchUpper),        perf + 50,  kPatchSize      },
                { static_cast<uint32_t>(jeLib::PerformanceData::PatchLower),        perf + 289, kPatchSize      },
            };

            for(const auto& blk : blocks)
            {
                const uint32_t addr = addrBase | blk.addressOffset;
                auto addr4 = jeLib::State::toAddress(addr);
                auto syx = jeLib::State::createHeader(
                    jeLib::SysexByte::CommandIdDataSet1,
                    jeLib::SysexByte::DeviceIdDefault, addr4);

                syx.insert(syx.end(), blk.data, blk.data + blk.size);
                jeLib::State::createFooter(syx);

                sysexOut.insert(sysexOut.end(), syx.begin(), syx.end());
            }
        }

        return true;
    }

    static bool hasSuffix(const std::string& s, const char* suffix)
    {
        const auto len = std::strlen(suffix);
        if(s.size() < len) return false;
        for(size_t i = 0; i < len; ++i)
            if(std::tolower(static_cast<unsigned char>(s[s.size() - len + i])) !=
               std::tolower(static_cast<unsigned char>(suffix[i])))
                return false;
        return true;
    }

    bool HeadlessProcessor::loadPresetFromFile(const std::string& filePath,
                                               const std::string& patchName,
                                               int programIndex)
    {
        // Ayumi: .ay patch files go directly to the device — no sysex involved.
        if(m_synthType == SynthType::Ayumi && hasSuffix(filePath, ".ay"))
        {
            auto* dev = getAyumiDevice();
            if(!dev) return false;

            if(!dev->loadPatchFile(filePath)) return false;

            m_sysexFilePath  = filePath;
            m_patchName      = patchName.empty() ? dev->getPatchName() : patchName;
            m_sysexData.clear();
            m_bankMessages.clear();
            m_programNames.clear();
            m_bankStride     = 1;
            m_currentProgram = 0;

            updateHostDisplay(juce::AudioProcessorListener::ChangeDetails()
                .withNonParameterStateChanged(true));
            return true;
        }

        // OpenB3: .fxp presets set the device parameters directly.
        if(m_synthType == SynthType::OpenB3 && hasSuffix(filePath, ".fxp"))
        {
            auto* dev = getOpenB3Device();
            if(!dev || !dev->loadPreset(filePath)) return false;

            m_sysexFilePath  = filePath;
            m_patchName      = patchName.empty() ? dev->getPatchName() : patchName;
            m_sysexData.clear();
            m_bankMessages.clear();
            m_programNames.clear();
            m_bankStride     = 1;
            m_currentProgram = 0;

            if(m_paramPool)
                m_paramPool->syncFromCcValues(dev->getCcValues());

            updateHostDisplay(juce::AudioProcessorListener::ChangeDetails()
                .withNonParameterStateChanged(true));
            return true;
        }


        // OPL3: .sbi files go directly to the device — no sysex involved.
        if(m_synthType == SynthType::OPL3 && hasSuffix(filePath, ".sbi"))
        {
            auto* dev = getOpl3Device();
            if(!dev) return false;

            if(!dev->loadSbi(filePath)) return false;

            m_sysexFilePath  = filePath;
            m_patchName      = patchName.empty()
                ? dev->getPatchName()
                : patchName;
            m_sysexData.clear();
            m_bankMessages.clear();
            m_programNames.clear();
            m_bankStride     = 1;
            m_currentProgram = 0;

            updateHostDisplay(juce::AudioProcessorListener::ChangeDetails()
                .withNonParameterStateChanged(true));
            return true;
        }

        // SID: .sng / .ins / .sid are multi-instrument banks loaded directly into the device.
        if(m_synthType == SynthType::SID
            && (hasSuffix(filePath, ".sng") || hasSuffix(filePath, ".ins") || hasSuffix(filePath, ".sid")))
        {
            auto* dev = getSidDevice();
            if(!dev) return false;

            if(!dev->loadBankFile(filePath)) return false;

            const int count = dev->getInstrumentCount();
            m_programNames.clear();
            m_programNames.reserve(static_cast<size_t>(count));
            for(int i = 1; i <= count; ++i)
                m_programNames.push_back(dev->getInstrumentName(i));

            // Auto-select first instrument
            if(count > 0)
                dev->selectInstrument(programIndex >= 0 && programIndex < count
                                      ? programIndex + 1 : 1);

            m_sysexFilePath  = filePath;
            m_patchName      = patchName.empty()
                ? (count > 0 ? dev->getCurrentPatchName() : std::string{})
                : patchName;
            m_sysexData.clear();
            m_bankMessages.clear();
            m_bankStride     = 1;
            m_currentProgram = (count > 0) ? std::max(0, programIndex) : 0;

            updateHostDisplay(juce::AudioProcessorListener::ChangeDetails()
                .withNonParameterStateChanged(true));
            return true;
        }

        std::ifstream f(filePath, std::ios::binary);
        if(!f.is_open())
        {
            fprintf(stderr, "[Retromulator] Cannot open sysex file: %s\n", filePath.c_str());
            return false;
        }

        std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)),
                                   std::istreambuf_iterator<char>());

        // JP-8000 Performance Manager files need conversion to sysex
        if(hasSuffix(filePath, ".pfm"))
        {
            std::vector<uint8_t> sysexData;
            if(!convertPfmToSysex(data, sysexData))
            {
                fprintf(stderr, "[Retromulator] Invalid .pfm file: %s\n", filePath.c_str());
                return false;
            }
            data = std::move(sysexData);
        }

        const auto sep = filePath.find_last_of("/\\");
        const std::string autoName = patchName.empty()
            ? ((sep == std::string::npos) ? filePath : filePath.substr(sep + 1))
            : patchName;

        return loadPreset(data, filePath, autoName, programIndex);
    }

    // ── Sound file loading (Akai S1000) ────────────────────────────────────────

    akaiLib::Device* HeadlessProcessor::getAkaiDevice() const
    {
        if(m_synthType != SynthType::AkaiS1000)
            return nullptr;
        return dynamic_cast<akaiLib::Device*>(m_device.get());
    }

    openWurliLib::Device* HeadlessProcessor::getOpenWurliDevice() const
    {
        if(m_synthType != SynthType::OpenWurli)
            return nullptr;
        return dynamic_cast<openWurliLib::Device*>(m_device.get());
    }

    opl3Lib::Device* HeadlessProcessor::getOpl3Device() const
    {
        if(m_synthType != SynthType::OPL3)
            return nullptr;
        return dynamic_cast<opl3Lib::Device*>(m_device.get());
    }

    sidLib::Device* HeadlessProcessor::getSidDevice() const
    {
        if(m_synthType != SynthType::SID)
            return nullptr;
        return dynamic_cast<sidLib::Device*>(m_device.get());
    }

    emu88Lib::HardwareDevice* HeadlessProcessor::getEmu88Device() const
    {
        if(m_synthType != SynthType::Emu88)
            return nullptr;
        return dynamic_cast<emu88Lib::HardwareDevice*>(m_device.get());
    }

    int HeadlessProcessor::getEmu88Model() const
    {
        const auto* dev = getEmu88Device();
        return dev ? static_cast<int>(dev->model()) : -1;
    }

    int HeadlessProcessor::getEmu88Part() const
    {
        return m_paramPool ? m_paramPool->getPartChannel() : 0;
    }

    void HeadlessProcessor::setEmu88Part(const int part)
    {
        if(!m_paramPool || part < 0 || part > 15)
            return;
        m_paramPool->setPartChannel(static_cast<uint8_t>(part));
        // The visible parameters belong to the new part now, so stale edits from the old
        // one must not be resent on top of it.
        m_paramPool->clearTouched();
        clearBoardEdits();
        // Drum parts list kits, melodic parts list tones.
        loadEmu88ToneNames();
    }

    void HeadlessProcessor::resetEmu88Parts()
    {
        // A fresh board (or a GS/GM reset) puts every part back on program 0 and bank 0,
        // so the cache that feeds the tone display has to follow it.
        m_emu88PartPrograms.fill(0);
        m_emu88PartBankMsb.fill(0);
        m_emu88PartBankLsb.fill(0);
        // A GS reset also puts the rhythm assignment back: part 10 drums, the rest melodic.
        m_emu88PartRhythm.fill(0);
        m_emu88PartRhythm[9] = 1;
        if(m_synthType == SynthType::Emu88)
            loadEmu88ToneNames();
    }

    namespace
    {
        // GS DT1 "Use For Rhythm Part" at 40 1x 15. The part blocks are not the channel
        // order: block 0 is part 10, blocks 1-9 are parts 1-9, blocks 10-15 parts 11-16.
        std::vector<uint8_t> buildEmu88RhythmSysex(const int part, const int value)
        {
            const auto block = static_cast<uint8_t>(part == 9 ? 0 : part < 9 ? part + 1 : part);
            const uint8_t a1 = 0x40, a2 = static_cast<uint8_t>(0x10 | block), a3 = 0x15;
            const auto v   = static_cast<uint8_t>(value & 0x7f);
            const auto chk = static_cast<uint8_t>((128 - ((a1 + a2 + a3 + v) & 0x7f)) & 0x7f);
            return {0xf0, 0x41, 0x10, 0x42, 0x12, a1, a2, a3, v, chk, 0xf7};
        }
    }

    void HeadlessProcessor::sendEmu88PartPrograms()
    {
        if(m_synthType != SynthType::Emu88)
            return;

        // A part that was switched to drums (or away from the default part 10) goes back
        // first: it decides whether the program that follows is read as a kit or a tone.
        for(size_t ch = 0; ch < m_emu88PartRhythm.size(); ++ch)
        {
            const int r = m_emu88PartRhythm[ch];
            if(r == (ch == 9 ? 1 : 0))
                continue;
            sendSysex(buildEmu88RhythmSysex(static_cast<int>(ch), r));
        }

        // Every part gets its program, including program 0. A part the song put on 0 is
        // indistinguishable from an untouched one in the cache, and skipping it left the
        // board on whatever the boot happened to load.
        for(size_t ch = 0; ch < m_emu88PartPrograms.size(); ++ch)
        {
            const int prog = m_emu88PartPrograms[ch];
            // A drum part reads the program as a kit number and ignores the bank.
            if(!isEmu88PartRhythm(static_cast<int>(ch)))
            {
                // The part's own bank, not 0: a GS variation lives in the bank, so sending
                // 0 here would drop every part back to its capital tone.
                addMidiEvent({synthLib::MidiEventSource::Editor,
                    static_cast<uint8_t>(synthLib::M_CONTROLCHANGE | ch), 0,
                    static_cast<uint8_t>(m_emu88PartBankMsb[ch] & 0x7f)});
                addMidiEvent({synthLib::MidiEventSource::Editor,
                    static_cast<uint8_t>(synthLib::M_CONTROLCHANGE | ch), 32,
                    static_cast<uint8_t>(m_emu88PartBankLsb[ch] & 0x7f)});
            }
            addMidiEvent({synthLib::MidiEventSource::Editor,
                static_cast<uint8_t>(synthLib::M_PROGRAMCHANGE | ch),
                static_cast<uint8_t>(prog & 0x7f), 0});
        }
    }

    void HeadlessProcessor::setEmu88PartProgram(const int part, const int program)
    {
        if(m_synthType != SynthType::Emu88 || part < 0 || part > 15)
            return;
        if(m_emu88PartPrograms[static_cast<size_t>(part)] == program)
            return;

        m_emu88PartPrograms[static_cast<size_t>(part)] = program;

        const auto ch = static_cast<uint8_t>(part);
        // A drum part reads the program as a kit number and ignores the bank. The others
        // keep the variation the part already has rather than being forced back to 0.
        if(!isEmu88PartRhythm(part))
        {
            addMidiEvent({synthLib::MidiEventSource::Editor,
                static_cast<uint8_t>(synthLib::M_CONTROLCHANGE | ch), 0,
                static_cast<uint8_t>(m_emu88PartBankMsb[static_cast<size_t>(part)] & 0x7f)});
            addMidiEvent({synthLib::MidiEventSource::Editor,
                static_cast<uint8_t>(synthLib::M_CONTROLCHANGE | ch), 32,
                static_cast<uint8_t>(m_emu88PartBankLsb[static_cast<size_t>(part)] & 0x7f)});
        }
        addMidiEvent({synthLib::MidiEventSource::Editor,
            static_cast<uint8_t>(synthLib::M_PROGRAMCHANGE | ch),
            static_cast<uint8_t>(program & 0x7f), 0});

        // Editing the visible part must move the tone list and patch name with it.
        if(part == getEmu88Part())
        {
            m_currentProgram = program;
            if(program >= 0 && program < static_cast<int>(m_programNames.size()))
                m_patchName = m_programNames[static_cast<size_t>(program)];
            updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
        }
    }

    void HeadlessProcessor::onEmu88ProgramChange(const int part, const int program)
    {
        if(m_synthType != SynthType::Emu88 || part < 0 || part > 15)
            return;
        if(m_emu88PartPrograms[static_cast<size_t>(part)] == program)
            return;

        // The board already made this change, so only the cached view follows it: sending
        // it back would fight a MIDI file that is driving the parts.
        m_emu88PartPrograms[static_cast<size_t>(part)] = program;
        m_emu88PartProgramDirty.store(true, std::memory_order_release);
    }

    bool HeadlessProcessor::isEmu88PartRhythm(const int part) const
    {
        if(part < 0 || part > 15)
            return false;
        return m_emu88PartRhythm[static_cast<size_t>(part)] != 0;
    }

    void HeadlessProcessor::setEmu88PartRhythm(const int part, const int value)
    {
        if(m_synthType != SynthType::Emu88 || part < 0 || part > 15)
            return;
        if(m_emu88PartRhythm[static_cast<size_t>(part)] == value)
            return;

        m_emu88PartRhythm[static_cast<size_t>(part)] = value;
        sendSysex(buildEmu88RhythmSysex(part, value));

        // The program means a kit now rather than a tone (or the other way round), so the
        // board is told again what to make of the one this part holds.
        addMidiEvent({synthLib::MidiEventSource::Editor,
            static_cast<uint8_t>(synthLib::M_PROGRAMCHANGE | static_cast<uint8_t>(part)),
            static_cast<uint8_t>(m_emu88PartPrograms[static_cast<size_t>(part)] & 0x7f), 0});

        if(part == getEmu88Part())
            loadEmu88ToneNames();
    }

    void HeadlessProcessor::onEmu88Sysex(const std::vector<uint8_t>& data)
    {
        if(m_synthType != SynthType::Emu88)
            return;

        // Roland DT1: F0 41 <dev> 42 12 <a1 a2 a3> <data...> <sum> F7. Only the one-byte
        // form is read here, which is what carries Use For Rhythm Part.
        if(data.size() < 11 || data[0] != 0xf0 || data[1] != 0x41 || data[3] != 0x42 || data[4] != 0x12)
            return;

        const uint8_t a1 = data[5], a2 = data[6], a3 = data[7];

        // Part parameters live at 40 1x 00.., where x is the part block. The blocks are
        // not the channel order: block 0 is part 10, blocks 1-9 are parts 1-9, and
        // blocks 10-15 are parts 11-16.
        if(a1 != 0x40 || (a2 & 0xf0) != 0x10 || a3 != 0x15)
            return;

        const int block = a2 & 0x0f;
        const int part  = block == 0 ? 9 : block <= 9 ? block - 1 : block;
        const int value = data[8] & 0x7f;
        if(m_emu88PartRhythm[static_cast<size_t>(part)] == value)
            return;
        m_emu88PartRhythm[static_cast<size_t>(part)] = value;

        // The tone list names kits or tones depending on this, so it is rebuilt on the
        // message thread, which is the only one allowed to touch it.
        if(part == getEmu88Part())
            m_emu88ToneListDirty.store(true, std::memory_order_release);
    }

    void HeadlessProcessor::onEmu88BankSelect(const int part, const int cc, const int value)
    {
        if(m_synthType != SynthType::Emu88 || part < 0 || part > 15)
            return;
        auto& bank = (cc == 0) ? m_emu88PartBankMsb[static_cast<size_t>(part)]
                               : m_emu88PartBankLsb[static_cast<size_t>(part)];
        if(bank == value)
            return;
        bank = value;

        // The tone the shown part plays has a different name on another variation, so the
        // list follows it. This runs on the audio thread, so the rebuild is deferred.
        if(part == getEmu88Part())
            m_emu88ToneListDirty.store(true, std::memory_order_release);
    }

    int HeadlessProcessor::getEmu88PartBank(const int part, const int cc) const
    {
        if(m_synthType != SynthType::Emu88 || part < 0 || part > 15)
            return 0;
        return (cc == 0) ? m_emu88PartBankMsb[static_cast<size_t>(part)]
                         : m_emu88PartBankLsb[static_cast<size_t>(part)];
    }

    void HeadlessProcessor::setEmu88PartBank(const int part, const int cc, const int value)
    {
        if(m_synthType != SynthType::Emu88 || part < 0 || part > 15)
            return;
        // A drum part reads the program as a kit number and ignores the bank.
        if(isEmu88PartRhythm(part))
            return;
        // The editor's timer mirrors the bank back into the host parameters, and the host
        // echoes that into setValue, which lands here again. Acting on the echo would
        // re-send a program change every block, so only a real change is sent.
        if(getEmu88PartBank(part, cc) == value)
            return;

        onEmu88BankSelect(part, cc, value);

        const auto ch = static_cast<uint8_t>(part);
        addMidiEvent({synthLib::MidiEventSource::Editor,
            static_cast<uint8_t>(synthLib::M_CONTROLCHANGE | ch), static_cast<uint8_t>(cc == 0 ? 0 : 32),
            static_cast<uint8_t>(value & 0x7f)});
        // A bank select only takes effect on the next program change, so the part's
        // program is re-sent to make the variation audible straight away.
        addMidiEvent({synthLib::MidiEventSource::Editor,
            static_cast<uint8_t>(synthLib::M_PROGRAMCHANGE | ch),
            static_cast<uint8_t>(m_emu88PartPrograms[static_cast<size_t>(part)] & 0x7f), 0});

        // The tone list names the tone each program plays, and this part just changed
        // which one that is, so the row it sits on is named again.
        if(part == getEmu88Part())
            loadEmu88ToneNames();
    }

    void HeadlessProcessor::restoreEmu88Parts(const int part)
    {
        if(m_synthType != SynthType::Emu88)
            return;

        // A different board has different tone and kit tables, so the name cache that
        // feeds the tone list and the parameter text is rebuilt before anything reads it.
        cacheEmu88Names();

        // The board has just booted and drops MIDI until it is up, so the programs go
        // out on the boot-settled tick instead of right now.
        m_pendingEmu88PartResend.store(true);
        if(!m_pendingResend.load())
        {
            m_resendBlocksRemaining = 100;
            m_pendingResend.store(true);
        }

        // Point the editor at the saved part; this reloads its tone list and picks up
        // that part's program from the cache.
        if(m_paramPool)
            m_paramPool->setPartChannel(static_cast<uint8_t>(part));
        loadEmu88ToneNames();
    }

    void HeadlessProcessor::sendSysex(const std::vector<uint8_t>& data)
    {
        if(data.empty())
            return;
        synthLib::SMidiEvent ev(synthLib::MidiEventSource::Editor);
        ev.sysex.assign(data.begin(), data.end());
        addMidiEvent(ev);
    }

    // ── Demo sequence ─────────────────────────────────────────────────────────
    //
    // Auditions the loaded board without external MIDI: four melodic parts plus drums,
    // each with its own program, so it shows off the multitimbral voice rather than one
    // instrument. Sequenced on the audio thread with sample offsets.
    //
    // ch 0 piano, ch 1 strings, ch 2 bass, ch 3 brass, ch 9 drums.

    namespace
    {
        // Channels the demo sets a program on, and so has to hand back afterwards.
        constexpr uint8_t g_demoChannels[] = {0, 1, 2, 3, 9};

        // Time-sorted so one index walks the whole sequence. Kept constant rather than
        // built on first use: this is read from the audio thread.
        constexpr struct { double seconds; uint8_t a, b, c; } g_demoSteps[] =
        {
            // Setup: bank select MSB/LSB then program, per part. Drums take no bank.
            {0.00, 0xB0,  0,  0}, {0.00, 0xB0, 32,  0}, {0.00, 0xC0,  0, 0},  // piano
            {0.00, 0xB1,  0,  0}, {0.00, 0xB1, 32,  0}, {0.00, 0xC1, 48, 0},  // strings
            {0.00, 0xB2,  0,  0}, {0.00, 0xB2, 32,  0}, {0.00, 0xC2, 33, 0},  // bass
            {0.00, 0xB3,  0,  0}, {0.00, 0xB3, 32,  0}, {0.00, 0xC3, 61, 0},  // brass
            {0.00, 0xC9,  0,  0},                                             // drum kit

            // Bar 1: chord on piano, root on bass, kick + hat.
            {0.50, 0x90, 60, 100}, {0.50, 0x90, 64, 100}, {0.50, 0x90, 67, 100},
            {0.50, 0x92, 36,  110},
            {0.50, 0x99, 36, 120}, {0.52, 0x89, 36, 0},
            {0.50, 0x99, 42,  80}, {0.52, 0x89, 42, 0},
            {0.75, 0x99, 42,  70}, {0.77, 0x89, 42, 0},

            // Strings enter under the chord.
            {1.00, 0x91, 55,  70}, {1.00, 0x91, 60,  70},
            {1.00, 0x99, 38, 110}, {1.02, 0x89, 38, 0},   // snare
            {1.00, 0x99, 42,  80}, {1.02, 0x89, 42, 0},
            {1.25, 0x99, 42,  70}, {1.27, 0x89, 42, 0},

            {1.50, 0x80, 60, 0},   {1.50, 0x80, 64, 0},   {1.50, 0x80, 67, 0},
            {1.50, 0x82, 36, 0},

            // Bar 2: F major, brass stab on top.
            {1.50, 0x90, 65, 100}, {1.50, 0x90, 69, 100}, {1.50, 0x90, 72, 100},
            {1.50, 0x92, 41, 110},
            {1.50, 0x93, 77,  95},
            {1.50, 0x99, 36, 120}, {1.52, 0x89, 36, 0},
            {1.50, 0x99, 42,  80}, {1.52, 0x89, 42, 0},
            {1.75, 0x99, 42,  70}, {1.77, 0x89, 42, 0},

            {1.90, 0x83, 77, 0},
            {2.00, 0x91, 55, 0},   {2.00, 0x91, 60, 0},
            {2.00, 0x91, 57,  70}, {2.00, 0x91, 65,  70},
            {2.00, 0x99, 38, 110}, {2.02, 0x89, 38, 0},
            {2.00, 0x99, 42,  80}, {2.02, 0x89, 42, 0},
            {2.25, 0x99, 42,  70}, {2.27, 0x89, 42, 0},

            // Bar 3: back to C, everything together, then release.
            {2.50, 0x80, 65, 0},   {2.50, 0x80, 69, 0},   {2.50, 0x80, 72, 0},
            {2.50, 0x82, 41, 0},
            {2.50, 0x90, 60,  100},{2.50, 0x90, 64, 100}, {2.50, 0x90, 67, 100},
            {2.50, 0x90, 72, 100},
            {2.50, 0x92, 36, 110},
            {2.50, 0x93, 79,  95},
            {2.50, 0x99, 36, 120}, {2.52, 0x89, 36, 0},
            {2.50, 0x99, 49, 100}, {2.52, 0x89, 49, 0},   // crash

            {3.50, 0x83, 79, 0},
            {3.50, 0x91, 57, 0},   {3.50, 0x91, 65, 0},
            {4.00, 0x80, 60, 0},   {4.00, 0x80, 64, 0},   {4.00, 0x80, 67, 0},
            {4.00, 0x80, 72, 0},   {4.00, 0x82, 36, 0},
        };
    }

    void HeadlessProcessor::triggerDemoSequence()
    {
        // Snapshot here, on the message thread that owns the cache: the audio thread
        // replays it when the demo ends, and this is the state the user expects back.
        for(size_t i = 0; i < m_demoSeqRestore.size(); ++i)
            m_demoSeqRestore[i] = m_emu88PartPrograms[g_demoChannels[i]];
        m_demoSeqArmed.store(true);
    }

    void HeadlessProcessor::processDemoSequence(const uint32_t numSamples, const double sampleRate)
    {
        if(m_demoSeqArmed.exchange(false))
        {
            m_demoSeqRunning = true;
            m_demoSeqSamples = 0;
            m_demoSeqIndex   = 0;
        }

        if(!m_demoSeqRunning || sampleRate <= 0.0)
            return;

        constexpr size_t stepCount = std::size(g_demoSteps);

        const auto blockEnd = m_demoSeqSamples + numSamples;
        while(m_demoSeqIndex < stepCount)
        {
            const auto& s = g_demoSteps[m_demoSeqIndex];
            const auto at = static_cast<uint64_t>(s.seconds * sampleRate + 0.5);
            if(at >= blockEnd)
                break;
            ++m_demoSeqIndex;

            synthLib::SMidiEvent ev(synthLib::MidiEventSource::Editor);
            ev.a = s.a;
            ev.b = s.b;
            ev.c = s.c;
            ev.offset = static_cast<uint32_t>(at > m_demoSeqSamples ? at - m_demoSeqSamples : 0);
            addMidiEvent(ev);
        }

        m_demoSeqSamples = blockEnd;

        if(m_demoSeqIndex >= stepCount)
        {
            m_demoSeqRunning = false;
            restoreDemoSequenceParts(numSamples ? numSamples - 1 : 0);
        }
    }

    void HeadlessProcessor::restoreDemoSequenceParts(const uint32_t offset)
    {
        // The demo puts its own tones on the parts it plays, so each one goes back to
        // the program the user had. Unlike sendEmu88PartPrograms this also restores a
        // part cached at program 0, which the demo would otherwise leave on its tone.
        for(size_t i = 0; i < m_demoSeqRestore.size(); ++i)
        {
            const uint8_t ch   = g_demoChannels[i];
            const int     prog = m_demoSeqRestore[i];
            // A drum part reads the program as a kit number and ignores the bank. The demo
            // left its own bank behind, so the user's variation goes back with the tone.
            if(!isEmu88PartRhythm(static_cast<int>(ch)))
            {
                addMidiEvent({synthLib::MidiEventSource::Editor,
                    static_cast<uint8_t>(synthLib::M_CONTROLCHANGE | ch), 0,
                    static_cast<uint8_t>(m_emu88PartBankMsb[ch] & 0x7f), offset});
                addMidiEvent({synthLib::MidiEventSource::Editor,
                    static_cast<uint8_t>(synthLib::M_CONTROLCHANGE | ch), 32,
                    static_cast<uint8_t>(m_emu88PartBankLsb[ch] & 0x7f), offset});
            }
            addMidiEvent({synthLib::MidiEventSource::Editor,
                static_cast<uint8_t>(synthLib::M_PROGRAMCHANGE | ch),
                static_cast<uint8_t>(prog & 0x7f), 0, offset});
        }
    }

    // ── MIDI file playback ────────────────────────────────────────────────────

    namespace
    {
        // Meter levels are fixed point so the whole row stays lock-free.
        constexpr int    kMidiLevelOne         = 1000;
        constexpr double kMidiLevelFallSeconds = 0.4;

        // The board answers a GS reset for roughly a third of a second. Real files open
        // with a GM System On or GS Reset in their first ticks, so playback starts ahead
        // of tick 0 and lets that settle, or every early event is swallowed.
        constexpr double kMidiPlayLeadInSeconds = 0.5;
        // A song's last event is often a note-on, so the tail is kept rather than
        // cutting the final chord off mid-release.
        constexpr double kMidiRenderTailSeconds = 4.0;
        // Time the board is run before a render starts, once after the reset and again
        // after the song's own setup messages. Long enough for a GS reset to land.
        constexpr double kMidiWarmUpSeconds = 0.5;
        constexpr int    kMp3BitRateKbps        = 320;
    }

    // Recent songs are remembered by file name, and the files themselves live in the
    // 88emu data folder, so the list still works after an iOS pick has gone out of scope.
    namespace
    {
        constexpr int kMaxRecentMidiFiles = 10;

        juce::File midiFolder()
        {
            return juce::File(juce::String(HeadlessProcessor::getSynthDataFolder(SynthType::Emu88))
                              + "MIDI/");
        }
    }

    namespace
    {
        std::vector<std::string> readRecentList(const char* attribute, const juce::File& folder)
        {
            std::vector<std::string> result;
            const auto file = juce::File(juce::String(HeadlessProcessor::getDataFolder()) + "settings.xml");
            if(!file.existsAsFile())
                return result;

            const auto xml = juce::XmlDocument::parse(file);
            if(!xml)
                return result;

            const auto list = xml->getStringAttribute(attribute);
            for(const auto& name : juce::StringArray::fromTokens(list, "\n", ""))
            {
                // A name whose copy has been deleted is dropped rather than offered.
                if(name.isNotEmpty() && folder.getChildFile(name).existsAsFile())
                    result.push_back(name.toStdString());
                if(static_cast<int>(result.size()) >= kMaxRecentMidiFiles)
                    break;
            }
            return result;
        }

        void addToRecentList(const char* attribute, const juce::File& folder, const std::string& fileName)
        {
            if(fileName.empty())
                return;

            juce::StringArray names;
            names.add(juce::String(fileName));
            for(const auto& existing : readRecentList(attribute, folder))
                names.addIfNotAlreadyThere(juce::String(existing));
            while(names.size() > kMaxRecentMidiFiles)
                names.remove(names.size() - 1);

            const auto file = juce::File(juce::String(HeadlessProcessor::getDataFolder()) + "settings.xml");
            std::unique_ptr<juce::XmlElement> xml;
            if(file.existsAsFile())
                xml = juce::XmlDocument::parse(file);
            if(!xml)
                xml = std::make_unique<juce::XmlElement>("RetromulatorSettings");

            xml->setAttribute(attribute, names.joinIntoString("\n"));
            xml->writeTo(file);
        }
    }

    std::vector<std::string> HeadlessProcessor::getRecentMidiFiles()
    {
        return readRecentList("recentMidiFiles", midiFolder());
    }

    void HeadlessProcessor::addRecentMidiFile(const std::string& fileName)
    {
        addToRecentList("recentMidiFiles", midiFolder(), fileName);
    }

    bool HeadlessProcessor::loadRecentMidiFile(const std::string& fileName)
    {
        const auto file = midiFolder().getChildFile(juce::String(fileName));
        juce::MemoryBlock block;
        if(!file.existsAsFile() || !file.loadFileAsData(block) || block.getSize() == 0)
            return false;

        const auto* raw = static_cast<const uint8_t*>(block.getData());
        std::vector<uint8_t> data(raw, raw + block.getSize());
        if(!loadMidiFile(std::move(data), fileName))
            return false;

        clearMidiPlaylist();
        addRecentMidiFile(fileName);
        return true;
    }

    int HeadlessProcessor::getMidiMeterBars() const
    {
        if(const auto* dev = getTrackerDevice())
            return dev->getMeterBars();
        return 16;
    }

    float HeadlessProcessor::getMidiChannelLevel(const int channel) const
    {
        // Trackermeister: the device maps its module channels onto the meter bars.
        if(const auto* dev = getTrackerDevice())
            return dev->getMeterLevel(channel);

        if(channel < 0 || channel >= static_cast<int>(m_midiChannelLevels.size()))
            return 0.0f;
        return static_cast<float>(m_midiChannelLevels[static_cast<size_t>(channel)]
                                      .load(std::memory_order_relaxed)) / kMidiLevelOne;
    }

    bool HeadlessProcessor::loadMidiFile(std::vector<uint8_t>&& data, const std::string& fileName)
    {
        std::vector<sc88smf::Event> events;
        std::string error;
        if(!sc88smf::parse(data, fileName, events, error))
            return false;

        std::vector<MidiSongEvent> song;
        song.reserve(events.size());
        for(auto& e : events)
            song.push_back({e.seconds, std::move(e.bytes), e.port});

        {
            // The audio thread walks the song list, so the swap waits for the block it
            // may be in the middle of. Everything costly already happened above.
            const juce::ScopedLock sl(getCallbackLock());
            m_midiSongEvents.swap(song);
            m_midiPlayState.store(MidiPlayState::Stopped);
            m_midiPlayRequest.store(false);
            m_midiStopRequest.store(false);
            m_midiEventIndex = 0;
            m_midiPlayPos    = 0.0;
        }

        m_midiFileData = std::move(data);
        m_midiFileName = fileName;
        return true;
    }

    // ── Playlist files, shared by the tracker and the MIDI player ────────────

    bool HeadlessProcessor::isPlaylistFile(const juce::File& file)
    {
        return file.hasFileExtension("m3u;m3u8");
    }

    namespace
    {
        using PlaylistFilter = bool (*)(const juce::File&);

        bool isTrackerModuleFile(const juce::File& file)
        {
            return trackerLib::isModuleExtension(
                file.getFileExtension().trimCharactersAtStart(".").toLowerCase().toStdString());
        }

        bool isMidiSongFile(const juce::File& file)
        {
            return file.hasFileExtension("mid;midi");
        }

        // Entries are relative to the playlist's own folder unless they are absolute.
        void readM3u(const juce::File& m3u, std::vector<std::string>& out, const PlaylistFilter wanted)
        {
            juce::StringArray lines;
            lines.addLines(m3u.loadFileAsString());
            for(const auto& raw : lines)
            {
                const auto line = raw.trim();
                if(line.isEmpty() || line.startsWithChar('#'))
                    continue;
                const auto file = juce::File::isAbsolutePath(line)
                    ? juce::File(line)
                    : m3u.getParentDirectory().getChildFile(line.replaceCharacter('\\', '/'));
                if(file.existsAsFile() && wanted(file))
                    out.push_back(file.getFullPathName().toStdString());
            }
        }

        // Files, folders (scanned recursively) and .m3u playlists, flattened to full paths.
        std::vector<std::string> collectPlaylistPaths(const std::vector<std::string>& paths, const PlaylistFilter wanted)
        {
            std::vector<std::string> list;

            for(const auto& path : paths)
            {
                const juce::File file{juce::String(path)};

                if(file.isDirectory())
                {
                    juce::Array<juce::File> found;
                    file.findChildFiles(found, juce::File::findFiles, true);
                    found.sort();
                    for(const auto& f : found)
                        if(wanted(f))
                            list.push_back(f.getFullPathName().toStdString());
                }
                else if(HeadlessProcessor::isPlaylistFile(file))
                    readM3u(file, list, wanted);
                else if(file.existsAsFile() && wanted(file))
                    list.push_back(path);
            }
            return list;
        }

        // Entries under the playlist's folder are written relative, so the folder can move.
        bool writeM3u(const std::vector<std::string>& paths, const juce::File& m3uFile)
        {
            if(paths.empty())
                return false;

            const auto folder = m3uFile.getParentDirectory();
            juce::String text("#EXTM3U\n");
            for(const auto& path : paths)
            {
                const juce::File file{juce::String(path)};
                text << (file.isAChildOf(folder) ? file.getRelativePathFrom(folder).replaceCharacter('\\', '/')
                                                 : file.getFullPathName()) << "\n";
            }
            return m3uFile.replaceWithText(text, false, false, "\n");
        }
    }

    // ── MIDI playlist ─────────────────────────────────────────────────────────

    bool HeadlessProcessor::openMidiPaths(const std::vector<std::string>& paths, const bool append)
    {
        auto list = collectPlaylistPaths(paths, isMidiSongFile);
        if(list.empty() || m_synthType != SynthType::Emu88 || m_renderActive.load())
            return false;

        if(append)
        {
            auto combined = m_midiPlaylist;
            // A song imported on its own becomes the first entry, from its copy in the MIDI folder.
            if(combined.empty() && hasMidiFile())
            {
                const auto copy = midiFolder().getChildFile(juce::String(m_midiFileName));
                if(copy.existsAsFile())
                    combined.push_back(copy.getFullPathName().toStdString());
            }
            const bool hadEntries = !combined.empty();
            const int index = m_midiPlaylistIndex;
            combined.insert(combined.end(), list.begin(), list.end());
            if(hadEntries)
            {
                setMidiPlaylist(std::move(combined), index);
                return true;
            }
            list = std::move(combined);
        }

        const auto previous = m_midiPlaylist;
        const int previousIndex = m_midiPlaylistIndex;

        setMidiPlaylist(std::move(list), -1);
        if(loadMidiPlaylistPosition(0, +1))
            return true;

        // nothing in there loads: what was there stays
        setMidiPlaylist(std::vector<std::string>(previous), previousIndex);
        return false;
    }

    void HeadlessProcessor::clearMidiPlaylist()
    {
        setMidiPlaylist({}, 0);
    }

    void HeadlessProcessor::setMidiPlaylist(std::vector<std::string>&& paths, const int index)
    {
        m_midiPlaylist = std::move(paths);
        const int count = static_cast<int>(m_midiPlaylist.size());
        m_midiPlaylistIndex = count == 0 || index < 0 ? 0 : juce::jlimit(0, count - 1, index);
        m_midiOrder.reset(count, index < 0 ? -1 : m_midiPlaylistIndex, m_midiShuffle);
        if(index < 0)
            m_midiPlaylistIndex = m_midiOrder.indexAt(0);
        m_midiPlaylistActive.store(isMidiPlaylistMode());
        m_midiSongFinished.store(false);
        m_midiPlaylistStep.store(0);
        updatePlaylistTimer();
    }

    bool HeadlessProcessor::loadMidiPlaylistPosition(const int position, const int direction)
    {
        const int count = static_cast<int>(m_midiPlaylist.size());
        if(count == 0)
            return false;

        const int step = direction < 0 ? -1 : 1;

        for(int tries = 0; tries < count; ++tries)
        {
            const int i = m_midiOrder.indexAt(position + tries * step);
            const juce::File file{juce::String(m_midiPlaylist[static_cast<size_t>(i)])};
            juce::MemoryBlock block;
            if(!file.existsAsFile() || !file.loadFileAsData(block) || block.getSize() == 0)
                continue;

            const auto* raw = static_cast<const uint8_t*>(block.getData());
            if(!loadMidiFile(std::vector<uint8_t>(raw, raw + block.getSize()), file.getFileName().toStdString()))
                continue;
            m_midiPlaylistIndex = i;
            return true;
        }
        return false;
    }

    bool HeadlessProcessor::playMidiPlaylistIndex(const int index)
    {
        if(!loadMidiPlaylistPosition(m_midiOrder.positionOf(index), +1))
            return false;
        playMidiFile();
        return true;
    }

    bool HeadlessProcessor::stepMidiPlaylist(const int delta)
    {
        if(!isMidiPlaylistMode()
           || !loadMidiPlaylistPosition(m_midiOrder.positionOf(m_midiPlaylistIndex) + delta, delta))
            return false;
        playMidiFile();
        return true;
    }

    bool HeadlessProcessor::exportMidiPlaylist(const juce::File& m3uFile) const
    {
        return writeM3u(m_midiPlaylist, m3uFile);
    }

    void HeadlessProcessor::setMidiShuffle(const bool enabled)
    {
        m_midiShuffle = enabled;
        writeSettingsBool("midiShuffle", enabled);
        m_midiOrder.reset(static_cast<int>(m_midiPlaylist.size()), m_midiPlaylistIndex, enabled);
    }

    void HeadlessProcessor::setMidiStopAtEnd(const bool enabled)
    {
        m_midiStopAtEnd = enabled;
        writeSettingsBool("midiStopAtEnd", enabled);
    }

    void HeadlessProcessor::playMidiFile()
    {
        if(m_midiSongEvents.empty())
            return;
        m_midiPlayRequest.store(true);
    }

    void HeadlessProcessor::stopMidiFile()
    {
        m_midiStopRequest.store(true);
    }

    void HeadlessProcessor::processMidiFile(const uint32_t numSamples, const double sampleRate)
    {
        const auto state = m_midiPlayState.load();

        if(m_midiStopRequest.exchange(false))
        {
            if(state != MidiPlayState::Stopped)
            {
                resetMidiModule(0);
                m_midiPlayState.store(MidiPlayState::Stopped);
            }
            m_midiPlayRequest.store(false);
            return;
        }

        if(m_midiPlayRequest.exchange(false))
        {
            // Also covers restarting mid-song: the board is handed back clean either way.
            resetMidiModule(0);
            m_midiPlayPos    = -kMidiPlayLeadInSeconds;
            m_midiEventIndex = 0;
            m_midiPlayState.store(MidiPlayState::LeadIn);
        }

        if(m_midiPlayState.load() == MidiPlayState::Stopped || sampleRate <= 0.0 || !numSamples)
            return;

        const double blockSeconds = static_cast<double>(numSamples) / sampleRate;
        const double blockEnd     = m_midiPlayPos + blockSeconds;

        while(m_midiEventIndex < m_midiSongEvents.size())
        {
            const auto& e = m_midiSongEvents[m_midiEventIndex];
            if(e.seconds >= blockEnd)
                break;
            ++m_midiEventIndex;
            if(e.bytes.empty())
                continue;

            // Events before the cursor belong to the lead-in window, not this block.
            const double delta  = e.seconds - m_midiPlayPos;
            const auto   offset = delta <= 0.0 ? 0u
                                : static_cast<uint32_t>(std::min<double>(delta * sampleRate,
                                                                         numSamples - 1));

            synthLib::SMidiEvent ev(synthLib::MidiEventSource::Editor);
            ev.offset = offset;
            ev.port   = e.port;
            if(e.bytes.front() == 0xf0)
            {
                ev.sysex.assign(e.bytes.begin(), e.bytes.end());
                if(ev.sysex.back() != 0xf7)
                    ev.sysex.push_back(0xf7);
                // A song may turn a part into a drum part, which changes what its program
                // means, so the cached view follows the message the board is about to get.
                onEmu88Sysex(ev.sysex);
            }
            else if(e.bytes.size() <= 3)
            {
                ev.a = e.bytes[0];
                ev.b = e.bytes.size() > 1 ? e.bytes[1] : 0;
                ev.c = e.bytes.size() > 2 ? e.bytes[2] : 0;
                // A song owns every part's tone while it plays, so the cached programs
                // follow it rather than drifting out of sync with the board.
                if((ev.a & 0xf0) == synthLib::M_PROGRAMCHANGE)
                    onEmu88ProgramChange(ev.a & 0x0f, ev.b);
                else if((ev.a & 0xf0) == synthLib::M_CONTROLCHANGE && (ev.b == 0 || ev.b == 32))
                    onEmu88BankSelect(ev.a & 0x0f, ev.b, ev.c);
                // A note-on drives that channel's meter bar to its velocity.
                else if((ev.a & 0xf0) == synthLib::M_NOTEON && ev.c)
                {
                    auto& level = m_midiChannelLevels[ev.a & 0x0f];
                    const auto v = static_cast<uint16_t>((ev.c * kMidiLevelOne) / 127);
                    if(v > level.load(std::memory_order_relaxed))
                        level.store(v, std::memory_order_relaxed);
                }
            }
            else
                continue;
            addMidiEvent(ev);
        }

        m_midiPlayPos = blockEnd;
        if(m_midiPlayPos >= 0.0)
            m_midiPlayState.store(MidiPlayState::Playing);

        // Decay the meter here rather than on read: the fall rate then follows the
        // block clock instead of however often the editor happens to repaint.
        const auto fall = static_cast<uint16_t>(
            std::max(1.0, kMidiLevelOne * blockSeconds / kMidiLevelFallSeconds));
        for(auto& level : m_midiChannelLevels)
        {
            const auto v = level.load(std::memory_order_relaxed);
            if(v)
                level.store(v > fall ? static_cast<uint16_t>(v - fall) : uint16_t{0},
                            std::memory_order_relaxed);
        }

        const bool finished = m_midiEventIndex >= m_midiSongEvents.size()
            && (m_midiSongEvents.empty()
                || m_midiPlayPos >= m_midiSongEvents.back().seconds + kMidiRenderTailSeconds);
        if(finished)
        {
            // The song's own tail is what the board is left holding, and it may well be
            // a fade to zero volume, so the end of a song resets like a stop does.
            resetMidiModule(numSamples - 1);
            m_midiPlayState.store(MidiPlayState::Stopped);
            m_midiSongFinished.store(true);
        }
    }

#ifdef RETRO_FREEZE
    // ── Freeze ────────────────────────────────────────────────────────────────

    namespace
    {
        // The host's playhead is only valid inside its own callback, the freeze thread gets this one.
        struct FreezePlayHead final : juce::AudioPlayHead
        {
            std::atomic<double> bpm{120.0};

            juce::Optional<PositionInfo> getPosition() const override
            {
                PositionInfo info;
                info.setBpm(bpm.load(std::memory_order_relaxed));
                info.setTimeSignature(TimeSignature{});
                info.setIsPlaying(false);
                info.setTimeInSamples(0);
                info.setTimeInSeconds(0.0);
                // no beat position: a stopped transport would stop clocks synced to the host (Modubox)
                return info;
            }
        };
    }

    juce::File HeadlessProcessor::freezeFile(const int quality) const
    {
        const auto q = static_cast<freeze::Quality>(std::clamp(quality, 0, 2));
        juce::String name;
        if(m_currentProgram >= 0 && m_currentProgram < static_cast<int>(m_programNames.size()))
            name = juce::String(m_programNames[static_cast<size_t>(m_currentProgram)]).trim();
        if(name.isEmpty())
            name = juce::String(m_patchName).trim();
        if(name.isEmpty())
            name = juce::String(synthTypeName(m_synthType)) + " " + freeze::qualityName(q);
        // several racks: a stack of its own, named after every rack's preset
        juce::String folder = synthFolderName(m_synthType);
        if(!m_rackChild && m_rackHost->getNumRacks() > 1)
        {
            folder = "Stacks";
            for(int i = 1; i < m_rackHost->getNumRacks(); ++i)
                if(auto* r = m_rackHost->getRack(i))
                {
                    auto part = juce::String(r->getPatchName()).trim();
                    if(part.isEmpty())
                        part = synthTypeName(r->getSynthType());
                    name << " + " << part;
                }
            name = name.substring(0, 100).trim();
        }
        auto base = juce::File::createLegalFileName(name).trim();
        if(base.isEmpty())
            base = "Freeze";
        return juce::File(juce::String(getDataFolder()) + "Freeze/" + folder).getChildFile(base + ".zbp");
    }

    bool HeadlessProcessor::startFreeze(const int quality, const bool replace)
    {
        if(m_freezeBusy.load() || m_frozen.load() || m_renderActive.load() || m_rackChild)
            return false;
        if(m_synthType == SynthType::None || m_synthType == SynthType::Trackermeister
           || m_isBooting.load() || m_editorOnly.load() || hasDeviceError())
            return false;

        m_registered.store(license::isRegistered(), std::memory_order_relaxed);
        if(!m_registered.load(std::memory_order_relaxed))
            return false;

        const double sampleRate = getSampleRate();
        if(sampleRate <= 0.0 || getBlockSize() <= 0)
            return false;

        std::vector<rack::RackMix> mixes;
        for(int i = 0; i < m_rackHost->getNumRacks(); ++i)
            mixes.push_back(m_rackHost->getMix(i));
        bool anySolo = false;
        for(const auto& m : mixes)
            anySolo = anySolo || m.solo;
        const auto audible = [anySolo](const rack::RackMix& m) { return !m.mute && (!anySolo || m.solo); };

        // one keyboard on one channel: the one most audible racks listen to
        const int preferred = m_synthType == SynthType::Emu88 ? getEmu88Part() + 1 : 1;
        int channel = preferred, best = -1;
        for(int k = 0; k < 16; ++k)
        {
            const int ch = 1 + (preferred - 1 + k) % 16;
            int count = 0;
            for(const auto& m : mixes)
                if(audible(m) && (m.midiChannel == 0 || m.midiChannel == ch))
                    ++count;
            if(count > best)
            {
                best = count;
                channel = ch;
            }
        }

        std::vector<freeze::KeySplit> splits;
        int keyLow = 127, keyHigh = 0, octave = 2;
        for(const auto& m : mixes)
        {
            if(m.midiChannel != 0 && m.midiChannel != channel)
                continue;
            freeze::KeySplit s;
            s.keyLow = m.keyLow;
            s.keyHigh = m.keyHigh;
            s.velLow = m.velLow;
            s.velHigh = m.velHigh;
            s.mute = !audible(m);
            splits.push_back(s);
            if(s.mute)
                continue;
            keyLow = std::min(keyLow, m.keyLow);
            keyHigh = std::max(keyHigh, m.keyHigh);
            octave = std::min(octave, m.octave);
        }
        // C2-C6 is sampled, the outer zones stretch over the rest
        keyLow = std::max(keyLow, 36);
        keyHigh = std::min(keyHigh, 84);
        if(keyHigh < keyLow)
            keyLow = keyHigh = juce::jlimit(36, 84, keyLow);
        if(best <= 0 || keyHigh < keyLow)
            return false;

        const auto q = static_cast<freeze::Quality>(std::clamp(quality, 0, 2));
        freeze::Program program;
        program.name = freezeFile(quality).getFileNameWithoutExtension();   // a stack names every rack
        program.playMode = 2;
        program.sampleRate = sampleRate;
        program.bitDepth = freeze::settingsFor(q).bitDepth;
        getStateInformation(program.retroState);

        const auto named = freezeFile(quality);
        if(named.getParentDirectory().createDirectory().failed())
            return false;
        // Keep Both picks a free name; Replace writes over the preset's own file once rendering succeeded
        const auto dest = replace ? named : named.getParentDirectory().getNonexistentChildFile(named.getFileNameWithoutExtension(), ".zbp", false);

        if(m_synthType == SynthType::Emu88)
            stopMidiFile();
        if(!m_freezePlayHead)
            m_freezePlayHead = std::make_unique<FreezePlayHead>();
        static_cast<FreezePlayHead&>(*m_freezePlayHead).bpm.store(m_lastHostBpm.load(std::memory_order_relaxed));

        m_freezeCancel.store(false);
        m_freezeProgress.store(0.0f);
        m_freezeResult.clear();
        m_freezeBusy.store(true);

        // clones boot here, on the message thread, like any new instance
        auto clones = std::make_shared<FreezeClones>();
        const auto zones = freeze::planZones(q, keyLow, keyHigh, splits, 1).size();
        const int spares = freezeSpareCount(mixes, static_cast<int>(zones));
        for(int i = 0; i < spares; ++i)
            if(auto clone = createFreezeClone(program.retroState, sampleRate, getBlockSize()))
            {
#ifdef RETRO_MACROS
                // a copy starts from the stored values: the macros' current ones go on before it renders
                if(m_macros)
                    m_macros->applyTo(*clone);
#endif
                clones->push_back(std::move(clone));
            }
        DBG("Freeze: " << clones->size() << " of " << spares << " spare instances ready");

        if(m_freezeThread && m_freezeThread->joinable())
            m_freezeThread->join();
        m_freezeThread = std::make_unique<std::thread>(
            [this, q, splits = std::move(splits), keyLow, keyHigh, channel, octave,
             program = std::move(program), dest, clones]() mutable
            {
                runFreeze(static_cast<int>(q), std::move(splits), keyLow, keyHigh, channel, octave,
                          std::move(program), dest, std::move(clones));
            });
        return true;
    }

    namespace
    {
        // Synchronous engines that are cheap to instance; DSP emulations boot for seconds and stay single.
        bool isLightFreezeCore(const SynthType t)
        {
            switch(t)
            {
                case SynthType::None:
                case SynthType::DX7:
                case SynthType::Matrix:
                case SynthType::OPL3:
                case SynthType::SID:
                case SynthType::Ayumi:
                case SynthType::OpenWurli:
                case SynthType::OpenB3:
                case SynthType::OPL:
                case SynthType::Discovery:
                case SynthType::OBXd:
                case SynthType::NordLead1:
                    return true;
                case SynthType::CA72:
                    return miniDHosted;
                case SynthType::Modubox:
                    return moduboxHosted;
                default:
                    return false;
            }
        }
    }

    int HeadlessProcessor::freezeSpareCount(const std::vector<rack::RackMix>& mixes, const int zones) const
    {
        if(zones < 8)
            return 0;
        int audible = 0;
        for(int i = 0; i < static_cast<int>(mixes.size()); ++i)
        {
            if(mixes[static_cast<size_t>(i)].mute)
                continue;
            ++audible;
            const auto* p = m_rackHost->getRack(i);
            if(!p || !isLightFreezeCore(p->getSynthType()) || p->isEditorOnly())
                return 0;
        }
        return std::clamp(juce::SystemStats::getNumCpus() / std::max(1, audible) - 1, 0, 3);
    }

    std::unique_ptr<HeadlessProcessor> HeadlessProcessor::createFreezeClone(const juce::MemoryBlock& state,
                                                                            const double sampleRate, const int blockSize)
    {
        auto clone = std::make_unique<HeadlessProcessor>(false);
        clone->m_freezeClone = true;
        clone->setNonRealtime(true);
        clone->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        clone->setRateAndBufferSizeDetails(sampleRate, blockSize);
        clone->prepareToPlay(sampleRate, blockSize);
        clone->updateLatencySamples();

        // light cores boot inside setStateInformation, so anything still pending here is not passed
        const bool ready = !clone->m_isBooting.load() && !clone->hasDeviceError() && !clone->m_editorOnly.load()
            && clone->m_synthType == m_synthType && clone->m_rackHost->getNumRacks() == m_rackHost->getNumRacks();
        if(!ready)
        {
            clone->releaseResources();
            return nullptr;
        }

        clone->m_lastHostBpm.store(m_lastHostBpm.load(std::memory_order_relaxed));
        auto playHead = std::make_unique<FreezePlayHead>();
        playHead->bpm.store(m_lastHostBpm.load(std::memory_order_relaxed));
        clone->m_freezePlayHead = std::move(playHead);
        clone->m_freezeLive.store(true);
        clone->m_rackHost->setOfflineParallel(true);
        return clone;
    }

    void HeadlessProcessor::cancelFreeze()
    {
        m_freezeCancel.store(true);
    }

    void HeadlessProcessor::stopFreezeThread()
    {
        // a prepare or release mid-freeze would change the chain under the render
        if(!m_freezeThread || !m_freezeThread->joinable())
            return;
        if(m_freezeBusy.load())
            m_freezeCancel.store(true);
        m_freezeThread->join();
    }

    void HeadlessProcessor::runFreeze(const int quality, std::vector<freeze::KeySplit> splits, const int keyLow,
                                      const int keyHigh, const int channel, const int octave,
                                      freeze::Program program, const juce::File dest,
                                      std::shared_ptr<FreezeClones> clones)
    {
        m_freezeLive.store(true, std::memory_order_release);
        {
            // waits out a live block that started before the flag
            const juce::ScopedLock sl(m_coreLock);
            setFreezeOffline(true);
        }
        m_rackHost->setOfflineParallel(true);

        freeze::RenderSetup setup;
        setup.quality = static_cast<freeze::Quality>(quality);
        setup.sampleRate = program.sampleRate;
        setup.blockSize = getBlockSize();
        setup.numChannels = std::max({2, getTotalNumInputChannels(), getTotalNumOutputChannels()});
        m_freezeDelaySeconds = freezeLatencySamples() / program.sampleRate;
        setup.midiChannel = channel;
        setup.keyLow = keyLow;
        setup.keyHigh = keyHigh;
        setup.splits = std::move(splits);
        setup.octave = octave;

        std::vector<freeze::Renderer::Worker> workers;
        workers.push_back({[this](juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) { return renderFreezeBlock(buffer, midi); },
                           freezeLatencySamples()});
        for(auto& clone : *clones)
        {
            auto* c = clone.get();
            workers.push_back({[c](juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) { return c->renderFreezeBlock(buffer, midi); },
                               c->freezeLatencySamples()});
        }

        [[maybe_unused]] const auto started = juce::Time::getMillisecondCounterHiRes();
        freeze::Renderer renderer(std::move(setup), std::move(workers), m_freezeCancel, m_freezeProgress);
        const auto rendered = renderer.render(program);
        DBG("Freeze: " << (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0 << " s with "
            << clones->size() << " spare instances, " << renderer.getRejectedWorkers().size() << " rejected");

        m_rackHost->setOfflineParallel(false);
        {
            const juce::ScopedLock sl(m_coreLock);
            setFreezeOffline(false);
        }

        juce::String result;
        if(m_freezeCancel.load())
            result = {};
        else if(rendered.failed())
            result = "error:" + rendered.getErrorMessage();
        else
        {
            // written beside it first, so a failed write never destroys the file it replaces
            const auto temp = dest.getSiblingFile(dest.getFileNameWithoutExtension() + ".writing.zbp");
            if(const auto written = freeze::writeZbp(program, temp); written.failed())
            {
                temp.deleteFile();
                result = "error:" + written.getErrorMessage();
            }
            else if(!temp.moveFileTo(dest))
            {
                temp.deleteFile();
                result = "error:The frozen file could not be saved over " + dest.getFileName() + ".";
            }
            else
                result = "ok:" + dest.getFullPathName();
        }
        program.zones.clear();

        // queued behind anything the clones posted while booting, so they go after it
        std::weak_ptr<bool> alive = m_rackAlive;
        juce::MessageManager::callAsync([this, alive, result, clones]
        {
            for(auto& clone : *clones)
                clone->releaseResources();
            clones->clear();
            if(alive.lock())
                finishFreeze(result);
        });
    }

    void HeadlessProcessor::finishFreeze(const juce::String& result)
    {
        juce::String outcome = result;
        if(outcome.startsWith("ok:"))
        {
            const auto path = outcome.fromFirstOccurrenceOf("ok:", false, false);
            if(!installFrozen(juce::File(path), m_freezeDelaySeconds))
                outcome = "error:" + path + " was written but could not be loaded";
        }
        m_freezeResult = outcome;
        m_freezeLive.store(false, std::memory_order_release);
        m_freezeBusy.store(false);
    }

    juce::String HeadlessProcessor::takeFreezeResult()
    {
        if(m_freezeBusy.load())
            return {};
        juce::String result;
        std::swap(result, m_freezeResult);
        return result;
    }

    juce::File HeadlessProcessor::getFrozenFile()
    {
        const juce::SpinLock::ScopedLockType sl(m_frozenLock);
        return m_frozenPlayer ? m_frozenPlayer->getFile() : juce::File();
    }

    bool HeadlessProcessor::canUnfreeze() const
    {
        return m_frozen.load();
    }

    bool HeadlessProcessor::unfreeze()
    {
        if(!m_frozen.load())
            return false;
        dropFrozen();
        return true;
    }

    bool HeadlessProcessor::installFrozen(const juce::File& zbp, const double delaySeconds)
    {
        auto player = std::make_unique<freeze::Player>();
        if(!player->load(zbp))
            return false;
        player->prepare(getSampleRate(), delaySeconds);

        std::unique_ptr<freeze::Player> old;
        {
            const juce::SpinLock::ScopedLockType sl(m_frozenLock);
            old = std::move(m_frozenPlayer);
            m_frozenPlayer = std::move(player);
            m_frozen.store(true, std::memory_order_release);
        }
        return true;
    }

    void HeadlessProcessor::dropFrozen()
    {
        std::unique_ptr<freeze::Player> old;
        {
            const juce::SpinLock::ScopedLockType sl(m_frozenLock);
            old = std::move(m_frozenPlayer);
            m_frozen.store(false, std::memory_order_release);
        }
        // the chain missed every note played while frozen
        if(old)
            m_frozenNotesOff.store(true);
    }

    void HeadlessProcessor::setFreezeOffline(const bool offline)
    {
        // the board's worker thread would otherwise repeat frames when pumped faster than realtime
        for(int i = 0; i < m_rackHost->getNumRacks(); ++i)
            if(auto* p = m_rackHost->getRack(i))
                if(auto* dev = p->getEmu88Device())
                    dev->setOfflineRender(offline);
    }

    int HeadlessProcessor::freezeLatencySamples() const
    {
        return std::max(0, getLatencySamples() - m_fxChain->getLatencySamples());
    }

    bool HeadlessProcessor::renderFreezeBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
    {
        const juce::ScopedLock sl(m_coreLock);
        // a core change or boot from the message thread ends the freeze
        if(m_coreSuspended.load(std::memory_order_acquire) != 0 || m_isBooting.load())
            return false;
        // the master fx chain stays live after the freeze, so it is left out of the samples
        processChain(buffer, midi, true, m_freezePlayHead.get(), true, false);
        return true;
    }

    void HeadlessProcessor::processFreezeCore(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
    {
        juce::ScopedNoDenormals noDenormals;
        const int numSamples = buffer.getNumSamples();
        const int numIns = std::min(getTotalNumInputChannels(), buffer.getNumChannels());
        const int numOuts = std::min(getTotalNumOutputChannels(), buffer.getNumChannels());
        for(int c = numIns; c < numOuts; ++c)
            buffer.clear(c, 0, numSamples);

        synthLib::TAudioInputs inputs{};
        synthLib::TAudioOutputs outputs{};
        for(int c = 0; c < numIns && c < static_cast<int>(inputs.size()); ++c)
            inputs[static_cast<size_t>(c)] = buffer.getReadPointer(c);
        for(int c = 0; c < numOuts && c < static_cast<int>(outputs.size()); ++c)
            outputs[static_cast<size_t>(c)] = buffer.getWritePointer(c);

        // straight to the device: the routing matrix would also echo the notes to the editor and MIDI out
        for(const auto meta : midi)
        {
            if(meta.numBytes <= 0)
                continue;
            synthLib::SMidiEvent ev(synthLib::MidiEventSource::Host);
            if(meta.data[0] == 0xf0 || meta.numBytes > 3)
                ev.sysex.assign(meta.data, meta.data + meta.numBytes);
            else
            {
                ev.a = meta.data[0];
                ev.b = meta.numBytes > 1 ? meta.data[1] : 0;
                ev.c = meta.numBytes > 2 ? meta.data[2] : 0;
            }
            ev.offset = static_cast<uint32_t>(std::max(0, meta.samplePosition));
            getPlugin().addMidiEvent(ev);
        }
        midi.clear();

        const auto bpm = static_cast<float>(m_lastHostBpm.load(std::memory_order_relaxed));
        processBpm(bpm);
        getPlugin().process(inputs, outputs, static_cast<size_t>(numSamples), bpm, 0.0f, false);
        applyOutputGain(outputs, static_cast<size_t>(numSamples));
        m_midiOut.clear();
        getPlugin().getMidiOut(m_midiOut);
        m_midiOut.clear();
    }
#endif

    // ── Offline WAV render ────────────────────────────────────────────────────

    bool HeadlessProcessor::startMidiRender(const juce::URL& destUrl, const RenderFormat format)
    {
        if(m_synthType != SynthType::Emu88 || m_midiSongEvents.empty() || destUrl.isEmpty())
            return false;
#ifdef RETRO_FREEZE
        if(m_freezeBusy.load())
            return false;
#endif
        if(m_renderActive.exchange(true))
            return false;   // one at a time

        stopMidiFile();
        m_renderCancel.store(false);
        m_renderProgress.store(0.0f);

        if(m_renderThread && m_renderThread->joinable())
            m_renderThread->join();
        m_renderThread = std::make_unique<std::thread>([this, destUrl, format]
        {
            renderMidiToWav(destUrl, format);
            m_renderActive.store(false);
        });
        return true;
    }

    bool HeadlessProcessor::startMidiPlaylistRender(const juce::File& folder, const RenderFormat format)
    {
        if(m_synthType != SynthType::Emu88 || !isMidiPlaylistMode() || !folder.isDirectory())
            return false;
#ifdef RETRO_FREEZE
        if(m_freezeBusy.load())
            return false;
#endif
        if(m_renderActive.exchange(true))
            return false;   // one at a time

        stopMidiFile();
        m_renderCancel.store(false);
        m_renderProgress.store(0.0f);

        if(m_renderThread && m_renderThread->joinable())
            m_renderThread->join();
        m_renderThread = std::make_unique<std::thread>([this, folder, format]
        {
            renderMidiPlaylist(folder, format);
            m_renderActive.store(false);
        });
        return true;
    }

    void HeadlessProcessor::cancelMidiRender()
    {
        m_renderCancel.store(true);
    }

    namespace
    {
        constexpr double kMidiRenderRate  = 48000.0;
        constexpr int    kMidiRenderBlock = 512;
    }

    void HeadlessProcessor::beginMidiRender()
    {
        // Live audio must not touch the board while this runs: there is one device and
        // the render drives it at its own pace.
        suspendCore(true);
        // Preferred device rate 0, as the live path passes: the board picks its native
        // rate and the resampler bridges to 48 kHz.
        getPlugin().setHostSamplerate(static_cast<float>(kMidiRenderRate), 0.0f);
        getPlugin().setBlockSize(kMidiRenderBlock);
        // The board renders on its own thread, and the pump below outruns it. Offline
        // mode makes processAudio wait for each frame instead of repeating the last one.
        if(auto* dev = getEmu88Device())
            dev->setOfflineRender(true);
    }

    void HeadlessProcessor::endMidiRender()
    {
        resetMidiModule(0);
        m_renderProgress.store(1.0f);

        // Hand the board back to live audio at the rate it was using.
        if(auto* dev = getEmu88Device())
            dev->setOfflineRender(false);
        getPlugin().setHostSamplerate(static_cast<float>(getSampleRate()), 0.0f);
        getPlugin().setBlockSize(static_cast<uint32_t>(getBlockSize()));
        suspendCore(false);
    }

    void HeadlessProcessor::renderMidiToWav(const juce::URL& destUrl, const RenderFormat format)
    {
        beginMidiRender();
        renderMidiSong(m_midiSongEvents, destUrl, format, 0.0f, 1.0f);
        endMidiRender();
    }

    void HeadlessProcessor::renderMidiPlaylist(const juce::File& folder, const RenderFormat format)
    {
        beginMidiRender();

        const auto playlist = m_midiPlaylist;
        const auto count = playlist.size();
        const int digits = count > 99 ? 3 : 2;
        const juce::String extension = format == RenderFormat::Mp3 ? ".mp3" : ".wav";

        for(size_t i = 0; i < count && !m_renderCancel.load(); ++i)
        {
            const juce::File file{juce::String(playlist[i])};
            juce::MemoryBlock block;
            if(!file.existsAsFile() || !file.loadFileAsData(block) || block.getSize() == 0)
                continue;

            const auto* raw = static_cast<const uint8_t*>(block.getData());
            std::vector<sc88smf::Event> parsed;
            std::string error;
            if(!sc88smf::parse(std::vector<uint8_t>(raw, raw + block.getSize()),
                               file.getFileName().toStdString(), parsed, error))
                continue;

            std::vector<MidiSongEvent> song;
            song.reserve(parsed.size());
            for(auto& e : parsed)
                song.push_back({e.seconds, std::move(e.bytes), e.port});

            const auto name = juce::String(static_cast<int>(i) + 1).paddedLeft('0', digits) + " "
                            + file.getFileNameWithoutExtension() + extension;
            renderMidiSong(song, juce::URL(folder.getChildFile(name)), format,
                           static_cast<float>(i) / static_cast<float>(count), 1.0f / static_cast<float>(count));
        }

        endMidiRender();
    }

    void HeadlessProcessor::renderMidiSong(const std::vector<MidiSongEvent>& events, const juce::URL& destUrl,
                                           const RenderFormat format, const float progressStart, const float progressSpan)
    {
        constexpr double sampleRate = kMidiRenderRate;
        constexpr int    bitDepth   = 24;
        constexpr int    blockSize  = kMidiRenderBlock;

        if(events.empty())
            return;

        // Rendered here first. The chosen location may be a security-scoped iCloud or
        // Files URL, which cannot be written to as a plain path.
        const juce::File dest = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                    .getChildFile("retromulator_render.wav");
        dest.deleteFile();

        std::unique_ptr<juce::FileOutputStream> out(dest.createOutputStream());
        if(!out)
            return;

        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(
            wav.createWriterFor(out.get(), sampleRate, 2, bitDepth, {}, 0));
        if(!writer)
            return;
        out.release();   // the writer owns the stream from here

        // The song's own tail plus the lead-in it needs before tick 0.
        const double songEnd = events.back().seconds;
        const double total   = songEnd + kMidiRenderTailSeconds;

        // Local cursors: the live playback members belong to the audio thread.
        double pos        = -kMidiPlayLeadInSeconds;
        size_t eventIndex = 0;
        resetMidiModule(0);

        juce::AudioBuffer<float> buffer(2, blockSize);
        std::vector<synthLib::SMidiEvent> midiOut;

        // Run the board on for a moment before the song starts. A GS reset takes the
        // module a while to work through, and these files put their program changes on
        // tick 0 together with the first notes, so without this the reset is still
        // settling when they arrive and the notes sound on whatever patch was loaded
        // before. Rendering into a scratch buffer keeps it out of the file.
        const auto spin = [&](const double seconds)
        {
            const auto blocks = static_cast<int>(seconds * sampleRate / blockSize);
            for(int i = 0; i < blocks && !m_renderCancel.load(); ++i)
            {
                buffer.clear();
                float* outs[2] = {buffer.getWritePointer(0), buffer.getWritePointer(1)};
                const synthLib::TAudioInputs  ins{};
                const synthLib::TAudioOutputs outputs{outs[0], outs[1]};
                getPlugin().process(ins, outputs, blockSize, 120.0f, 0.0f, false);
                getPlugin().getMidiOut(midiOut);
                midiOut.clear();
            }
        };
        spin(kMidiWarmUpSeconds);

        // Then the song's own setup: everything it puts on tick 0 that is not a note,
        // so the programs, volumes and pans are in place before the first note-on. They
        // are consumed here, so the pump below starts at the first event it left.
        for(; eventIndex < events.size(); ++eventIndex)
        {
            const auto& e = events[eventIndex];
            if(e.seconds > 0.0)
                break;
            if(e.bytes.empty())
                continue;
            const auto status = static_cast<uint8_t>(e.bytes.front() & 0xf0);
            if(status == synthLib::M_NOTEON || status == synthLib::M_NOTEOFF)
                break;

            synthLib::SMidiEvent ev(synthLib::MidiEventSource::Editor);
            ev.port = e.port;
            if(e.bytes.front() == 0xf0)
            {
                ev.sysex.assign(e.bytes.begin(), e.bytes.end());
                if(ev.sysex.back() != 0xf7)
                    ev.sysex.push_back(0xf7);
            }
            else if(e.bytes.size() <= 3)
            {
                ev.a = e.bytes[0];
                ev.b = e.bytes.size() > 1 ? e.bytes[1] : 0;
                ev.c = e.bytes.size() > 2 ? e.bytes[2] : 0;
            }
            else
                continue;
            getPlugin().addMidiEvent(ev);
        }
        spin(kMidiWarmUpSeconds);

        while(pos < total && !m_renderCancel.load())
        {
            buffer.clear();

            // Same event pump as live playback, so the file matches what was heard.
            const double blockSeconds = blockSize / sampleRate;
            const double blockEnd     = pos + blockSeconds;
            while(eventIndex < events.size())
            {
                const auto& e = events[eventIndex];
                if(e.seconds >= blockEnd)
                    break;
                ++eventIndex;
                if(e.bytes.empty())
                    continue;

                const double delta  = e.seconds - pos;
                const auto   offset = delta <= 0.0 ? 0u
                    : static_cast<uint32_t>(std::min<double>(delta * sampleRate, blockSize - 1));

                synthLib::SMidiEvent ev(synthLib::MidiEventSource::Editor);
                ev.offset = offset;
                ev.port   = e.port;
                if(e.bytes.front() == 0xf0)
                {
                    ev.sysex.assign(e.bytes.begin(), e.bytes.end());
                    if(ev.sysex.back() != 0xf7)
                        ev.sysex.push_back(0xf7);
                }
                else if(e.bytes.size() <= 3)
                {
                    ev.a = e.bytes[0];
                    ev.b = e.bytes.size() > 1 ? e.bytes[1] : 0;
                    ev.c = e.bytes.size() > 2 ? e.bytes[2] : 0;
                }
                else
                    continue;
                getPlugin().addMidiEvent(ev);
            }
            pos = blockEnd;

            float* outs[2] = {buffer.getWritePointer(0), buffer.getWritePointer(1)};
            const synthLib::TAudioInputs  ins{};
            const synthLib::TAudioOutputs outputs{outs[0], outs[1]};
            getPlugin().process(ins, outputs, blockSize, 120.0f, 0.0f, false);
            getPlugin().getMidiOut(midiOut);
            midiOut.clear();

            writer->writeFromAudioSampleBuffer(buffer, 0, blockSize);

            const double done = (pos + kMidiPlayLeadInSeconds)
                              / (total + kMidiPlayLeadInSeconds);
            m_renderProgress.store(progressStart
                + progressSpan * static_cast<float>(juce::jlimit(0.0, 1.0, done)));
        }

        writer.reset();   // flushes the header

        deliverRender(dest, destUrl, format);
    }

    void HeadlessProcessor::deliverRender(const juce::File& dest, const juce::URL& destUrl, const RenderFormat format)
    {
        // MP3 is encoded from the finished WAV, so the emulation path is the same one
        // for both formats and only the container differs.
        juce::File source = dest;
        if(!m_renderCancel.load() && format == RenderFormat::Mp3)
        {
            const auto mp3 = dest.getSiblingFile("retromulator_render.mp3");
            mp3.deleteFile();
            if(encodeWavToMp3(dest.getFullPathName().toStdString(),
                              mp3.getFullPathName().toStdString(), kMp3BitRateKbps))
            {
                source = mp3;
                dest.deleteFile();
            }
        }

        if(m_renderCancel.load())
        {
            dest.deleteFile();
        }
        else
        {
            // Copy out to the picked location. The URL stream goes first: a chosen iOS
            // location is security-scoped, and getLocalFile still hands back a path there
            // that a plain copy cannot write to.
            // A local file stream appends, so an overwritten file has to go first.
            if(destUrl.isLocalFile())
                destUrl.getLocalFile().deleteFile();

            bool copied = false;
            if(auto outStream = destUrl.createOutputStream())
            {
                juce::FileInputStream in(source);
                if(in.openedOk())
                {
                    copied = outStream->writeFromInputStream(in, -1) > 0;
                    outStream->flush();
                }
            }
            if(!copied)
            {
                const auto destFile = destUrl.getLocalFile();
                if(destFile.getFullPathName().isNotEmpty())
                {
                    destFile.deleteFile();
                    copied = source.copyFileTo(destFile);
                }
            }
            if(copied)
                source.deleteFile();
        }
    }

    // ── Matrix LFO tempo sync ───────────────────────────────────────────────

    matrixLib::Device* HeadlessProcessor::getMatrixDevice() const
    {
        if(m_synthType != SynthType::Matrix)
            return nullptr;
        return dynamic_cast<matrixLib::Device*>(m_device.get());
    }

    int HeadlessProcessor::getMatrixLfoDivisionCount()
    {
        return static_cast<int>(matrixLib::Device::getLfoDivisionCount());
    }

    std::string HeadlessProcessor::getMatrixLfoDivisionName(const int division)
    {
        return matrixLib::Device::getLfoDivisionName(static_cast<uint32_t>(division));
    }

    void HeadlessProcessor::setMatrixLfoSync(const int lfo, const int division)
    {
        m_matrixLfoSync[lfo & 1] = division;
        applyMatrixLfoSync();
    }

    void HeadlessProcessor::applyMatrixLfoSync()
    {
        if(auto* dev = getMatrixDevice())
        {
            dev->setLfoSync(0, static_cast<uint32_t>(m_matrixLfoSync[0]));
            dev->setLfoSync(1, static_cast<uint32_t>(m_matrixLfoSync[1]));
        }
    }

    bool HeadlessProcessor::hasMatrixHostTempo() const
    {
        const auto* dev = getMatrixDevice();
        return dev && dev->hasTempoSource();
    }

    uint32_t HeadlessProcessor::getMatrixRomBankRuns()
    {
        return matrixLib::RomBankGenerator::completedRuns();
    }

    bool HeadlessProcessor::takeMatrixMemoryNotice()
    {
        if(!m_matrixMemoryNotice.exchange(false))
            return false;
        writeSettingsBool("matrixInternalMemoryNotice", true);
        return true;
    }

    bool HeadlessProcessor::restoreMatrixPatchByName(const std::string& name, const int program)
    {
        const auto wanted = juce::String(name).trim();
        if(wanted.isEmpty())
            return false;

        juce::Array<juce::File> files;
        juce::File(getSynthDataFolder(SynthType::Matrix)).findChildFiles(files, juce::File::findFiles, false, "*.syx");
        files.sort();

        juce::File found;
        int foundIndex = -1;
        for(const auto& f : files)
        {
            juce::MemoryBlock data;
            if(!f.loadFileAsData(data))
                continue;
            synthLib::SysexBufferList messages;
            const auto* p = static_cast<const uint8_t*>(data.getData());
            synthLib::MidiToSysex::extractSysexFromData(messages, synthLib::SysexBuffer(p, p + data.getSize()));
            for(size_t i = 0; i < messages.size(); ++i)
            {
                if(!matrixLib::patch::isSinglePatch(messages[i]) || juce::String(matrixLib::patch::getName(messages[i])).trim() != wanted)
                    continue;
                // the same name in several banks: the one at the saved program number wins
                if(foundIndex < 0 || static_cast<int>(i) == program)
                {
                    found = f;
                    foundIndex = static_cast<int>(i);
                }
                if(static_cast<int>(i) == program)
                    break;
            }
            if(foundIndex == program)
                break;
        }
        if(foundIndex < 0)
            return false;
        return loadPresetFromFile(found.getFullPathName().toStdString(), found.getFileNameWithoutExtension().toStdString(), foundIndex);
    }

    bool HeadlessProcessor::isMatrixLfoDivisionReachable(const int division) const
    {
        const auto* dev = getMatrixDevice();
        return dev && dev->isLfoDivisionReachable(static_cast<uint32_t>(division));
    }

    // ── DX7 ─────────────────────────────────────────────────────────────────

    template<typename G> static auto& dx7Ctrl(G&& g, int n)
    {
        n &= 3;
        return n == 0 ? g.wheel : n == 1 ? g.breath : n == 2 ? g.foot : g.aftertouch;
    }

    void HeadlessProcessor::setDx7Controller(const int n, const int range, const int assign)
    {
        m_dx7Fn = dx7Functions();
        auto& c = dx7Ctrl(m_dx7Fn, n);
        c.range = static_cast<uint8_t>(juce::jlimit(0, 99, range));
        c.assign = static_cast<uint8_t>(assign & 7);
        if(m_synthType == SynthType::DX7)
            applyDx7Controllers(m_device.get());
    }

    int HeadlessProcessor::getDx7CtrlRange(const int n) const { return dx7Ctrl(dx7Functions(), n).range; }
    int HeadlessProcessor::getDx7CtrlAssign(const int n) const { return dx7Ctrl(dx7Functions(), n).assign; }

    dx7clean::Global HeadlessProcessor::dx7Functions() const
    {
        if(m_synthType == SynthType::DX7)
            if(const auto* dx = dynamic_cast<const dx7Emu::Device*>(m_device.get()))
                if(const auto* g = dx->functions())
                    return *g;
        return m_dx7Fn;
    }

    void HeadlessProcessor::applyDx7Controllers(synthLib::Device* dev)
    {
        if(auto* dx = dynamic_cast<dx7Emu::Device*>(dev))
            dx->setFunctions(m_dx7Fn);
    }

    // ── Trackermeister ──────────────────────────────────────────────────────

    trackerLib::Device* HeadlessProcessor::getTrackerDevice() const
    {
        if(m_synthType != SynthType::Trackermeister)
            return nullptr;
        return dynamic_cast<trackerLib::Device*>(m_device.get());
    }

    bool HeadlessProcessor::hasTrackerModule() const
    {
        const auto* dev = getTrackerDevice();
        return dev && dev->hasModule();
    }

    bool HeadlessProcessor::loadTrackerModule(std::vector<uint8_t>&& data, const std::string& fileName)
    {
        auto* dev = getTrackerDevice();
        if(!dev || data.empty() || m_renderActive.load())
            return false;

        if(!dev->loadModule(data))
        {
            m_trackerFileData.clear();
            m_trackerFileName.clear();
            return false;
        }

        m_trackerFileData = std::move(data);
        m_trackerFileName = fileName;
        dev->setTempoSync(m_trackerTempoSync);
        applyTrackerStopAtEnd();
        return true;
    }

    void HeadlessProcessor::reloadTrackerModule()
    {
        auto* dev = getTrackerDevice();
        if(!dev)
            return;

        dev->setTempoSync(m_trackerTempoSync);
        applyTrackerStopAtEnd();

        // The bytes travel with the plugin state, so a rebooted device gets them back from here.
        if(!m_trackerFileData.empty() && !dev->loadModule(m_trackerFileData))
        {
            m_trackerFileData.clear();
            m_trackerFileName.clear();
        }
    }

    std::vector<std::string> HeadlessProcessor::getRecentTrackerModules()
    {
        return readRecentList("recentTrackerModules", juce::File());
    }

    void HeadlessProcessor::addRecentTrackerModule(const std::string& filePath)
    {
        addToRecentList("recentTrackerModules", juce::File(), filePath);
    }

    bool HeadlessProcessor::loadTrackerModuleFile(const std::string& filePath, const bool addToRecent)
    {
        const juce::File file{juce::String(filePath)};
        juce::MemoryBlock block;
        if(!file.existsAsFile() || !file.loadFileAsData(block) || block.getSize() == 0)
            return false;

        const auto* raw = static_cast<const uint8_t*>(block.getData());
        std::vector<uint8_t> data(raw, raw + block.getSize());
        if(!loadTrackerModule(std::move(data), file.getFileName().toStdString()))
            return false;

        if(addToRecent)
            addRecentTrackerModule(filePath);
        return true;
    }

    // ── Trackermeister playlist ─────────────────────────────────────────────

    bool HeadlessProcessor::openTrackerPaths(const std::vector<std::string>& paths)
    {
        auto list = collectPlaylistPaths(paths, isTrackerModuleFile);

        if(list.empty() || !getTrackerDevice() || m_renderActive.load())
            return false;

        const auto previous = m_trackerPlaylist;
        const int previousIndex = m_trackerPlaylistIndex;

        setTrackerPlaylist(std::move(list), -1);
        if(loadTrackerPlaylistPosition(0, +1))
        {
            // stepping through a playlist later does not churn the recent list
            addRecentTrackerModule(m_trackerPlaylist[static_cast<size_t>(m_trackerPlaylistIndex)]);
            return true;
        }

        // nothing in there loads: what was playing stays
        setTrackerPlaylist(std::vector<std::string>(previous), previousIndex);
        return false;
    }

    void HeadlessProcessor::setTrackerPlaylist(std::vector<std::string>&& paths, const int index)
    {
        m_trackerPlaylist = std::move(paths);
        const int count = static_cast<int>(m_trackerPlaylist.size());
        m_trackerPlaylistIndex = count == 0 || index < 0 ? 0 : juce::jlimit(0, count - 1, index);
        m_trackerOrder.reset(count, index < 0 ? -1 : m_trackerPlaylistIndex, m_trackerShuffle);
        if(index < 0)
            m_trackerPlaylistIndex = m_trackerOrder.indexAt(0);

        applyTrackerStopAtEnd();
        updatePlaylistTimer();
    }

    bool HeadlessProcessor::loadTrackerPlaylistPosition(const int position, const int direction)
    {
        const int count = static_cast<int>(m_trackerPlaylist.size());
        if(count == 0)
            return false;

        const int step = direction < 0 ? -1 : 1;

        for(int tries = 0; tries < count; ++tries)
        {
            const int i = m_trackerOrder.indexAt(position + tries * step);
            if(!loadTrackerModuleFile(m_trackerPlaylist[static_cast<size_t>(i)], false))
                continue;
            m_trackerPlaylistIndex = i;
            return true;
        }
        return false;
    }

    bool HeadlessProcessor::playTrackerPlaylistIndex(const int index)
    {
        if(!loadTrackerPlaylistPosition(m_trackerOrder.positionOf(index), +1))
            return false;
        playTracker();
        return true;
    }

    bool HeadlessProcessor::stepTrackerPlaylist(const int delta)
    {
        if(!isTrackerPlaylistMode()
           || !loadTrackerPlaylistPosition(m_trackerOrder.positionOf(m_trackerPlaylistIndex) + delta, delta))
            return false;
        playTracker();
        return true;
    }

    bool HeadlessProcessor::exportTrackerPlaylist(const juce::File& m3uFile) const
    {
        return writeM3u(m_trackerPlaylist, m3uFile);
    }

    void HeadlessProcessor::playTracker()
    {
        if(auto* dev = getTrackerDevice())
            dev->play();
    }

    void HeadlessProcessor::stopTracker()
    {
        if(auto* dev = getTrackerDevice())
            dev->stop();
    }

    bool HeadlessProcessor::hasTrackerHostTempo() const
    {
        const auto* dev = getTrackerDevice();
        return dev && dev->hasSyncBpm();
    }

    bool HeadlessProcessor::isTrackerPlaying() const
    {
        const auto* dev = getTrackerDevice();
        return dev && dev->isPlaying();
    }

    void HeadlessProcessor::setTrackerTempoSync(const bool enabled)
    {
        m_trackerTempoSync = enabled;
        if(auto* dev = getTrackerDevice())
            dev->setTempoSync(enabled);
    }

    void HeadlessProcessor::setTrackerStopAtEnd(const bool enabled)
    {
        m_trackerStopAtEnd = enabled;
        writeSettingsBool("trackerStopAtEnd", enabled);
        applyTrackerStopAtEnd();
    }

    void HeadlessProcessor::setTrackerShuffle(const bool enabled)
    {
        m_trackerShuffle = enabled;
        writeSettingsBool("trackerShuffle", enabled);
        // the song playing stays where it is, the rest of the order is drawn again
        m_trackerOrder.reset(static_cast<int>(m_trackerPlaylist.size()), m_trackerPlaylistIndex, enabled);
    }

    void HeadlessProcessor::setTrackerWaitPatternEnd(const bool enabled)
    {
        m_trackerWaitPatternEnd = enabled;
        writeSettingsBool("trackerWaitPatternEnd", enabled);
        applyTrackerStopAtEnd();
    }

    // A playlist always stops its songs at their end, the timer decides what comes next.
    void HeadlessProcessor::applyTrackerStopAtEnd()
    {
        if(auto* dev = getTrackerDevice())
        {
            dev->setStopAtEnd(isTrackerPlaylistMode() || m_trackerStopAtEnd);
            dev->setWaitPatternEnd(m_trackerWaitPatternEnd);
        }
    }

    void HeadlessProcessor::processBpm(const float bpm)
    {
#ifdef RETRO_FREEZE
        if(bpm > 0.0f)
            m_lastHostBpm.store(bpm, std::memory_order_relaxed);
#endif
        if(auto* dev = getTrackerDevice())
            dev->setHostBpm(bpm);
        if(auto* dev = getMatrixDevice())
            dev->setHostBpm(bpm);
    }

    bool HeadlessProcessor::startTrackerRender(const juce::URL& destUrl, const RenderFormat format)
    {
        if(!hasTrackerModule() || destUrl.isEmpty())
            return false;
#ifdef RETRO_FREEZE
        if(m_freezeBusy.load())
            return false;
#endif
        if(m_renderActive.exchange(true))
            return false;   // one at a time

        stopTracker();
        m_renderCancel.store(false);
        m_renderProgress.store(0.0f);

        if(m_renderThread && m_renderThread->joinable())
            m_renderThread->join();
        m_renderThread = std::make_unique<std::thread>([this, destUrl, format]
        {
            renderTrackerToWav(destUrl, format);
            m_renderActive.store(false);
        });
        return true;
    }

    bool HeadlessProcessor::startTrackerPlaylistRender(const juce::File& folder, const RenderFormat format)
    {
        if(!isTrackerPlaylistMode() || !hasTrackerModule() || !folder.isDirectory())
            return false;
#ifdef RETRO_FREEZE
        if(m_freezeBusy.load())
            return false;
#endif
        if(m_renderActive.exchange(true))
            return false;   // one at a time

        stopTracker();
        m_renderCancel.store(false);
        m_renderProgress.store(0.0f);

        if(m_renderThread && m_renderThread->joinable())
            m_renderThread->join();
        m_renderThread = std::make_unique<std::thread>([this, folder, format]
        {
            renderTrackerPlaylist(folder, format);
            m_renderActive.store(false);
        });
        return true;
    }

    namespace
    {
        constexpr double kTrackerRenderRate  = 48000.0;
        constexpr int    kTrackerRenderBlock = 512;
    }

    bool HeadlessProcessor::beginTrackerRender()
    {
        auto* dev = getTrackerDevice();
        if(!dev)
            return false;

        suspendCore(true);
        // The player runs at any of the common rates, so 48 kHz is asked for directly
        // and no resampler sits between the sinc interpolation and the file.
        getPlugin().setHostSamplerate(static_cast<float>(kTrackerRenderRate), static_cast<float>(kTrackerRenderRate));
        getPlugin().setBlockSize(kTrackerRenderBlock);

        m_trackerRenderSync = dev->getTempoSync();
        dev->setTempoSync(false);      // the file plays at the song's own tempo
        dev->setOfflineRender(true);
        return true;
    }

    void HeadlessProcessor::endTrackerRender()
    {
        m_renderProgress.store(1.0f);

        if(auto* dev = getTrackerDevice())
        {
            dev->stop();
            dev->setOfflineRender(false);
            dev->setTempoSync(m_trackerRenderSync);
        }
        getPlugin().setHostSamplerate(static_cast<float>(getSampleRate()), 0.0f);
        getPlugin().setBlockSize(static_cast<uint32_t>(getBlockSize()));
        suspendCore(false);
    }

    void HeadlessProcessor::renderTrackerSong(const juce::URL& destUrl, const RenderFormat format,
                                              const float progressStart, const float progressSpan)
    {
        constexpr int bitDepth = 24;
        // A module that never reaches its end (a jump into an endless loop) stops here.
        constexpr double maxSeconds = 30.0 * 60.0;

        auto* dev = getTrackerDevice();
        if(!dev)
            return;

        const juce::File dest = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                    .getChildFile("retromulator_render.wav");
        dest.deleteFile();

        std::unique_ptr<juce::FileOutputStream> out(dest.createOutputStream());
        if(!out)
            return;

        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(
            wav.createWriterFor(out.get(), kTrackerRenderRate, 2, bitDepth, {}, 0));
        if(!writer)
            return;
        out.release();   // the writer owns the stream from here

        dev->playFromOrder(0);

        juce::AudioBuffer<float> buffer(2, kTrackerRenderBlock);
        std::vector<synthLib::SMidiEvent> midiOut;
        const int orders = std::max(1, dev->getOrderCount());
        double seconds = 0.0;
        float furthest = 0.0f;   // position jumps and long patterns must not move the bar back

        while(!m_renderCancel.load() && seconds < maxSeconds)
        {
            buffer.clear();
            float* outs[2] = {buffer.getWritePointer(0), buffer.getWritePointer(1)};
            const synthLib::TAudioInputs  ins{};
            const synthLib::TAudioOutputs outputs{outs[0], outs[1]};
            getPlugin().process(ins, outputs, kTrackerRenderBlock, 120.0f, 0.0f, false);
            getPlugin().getMidiOut(midiOut);
            midiOut.clear();

            writer->writeFromAudioSampleBuffer(buffer, 0, kTrackerRenderBlock);
            seconds += kTrackerRenderBlock / kTrackerRenderRate;

            if(dev->hasEnded())
                break;

            const float done = (static_cast<float>(dev->getOrder()) + static_cast<float>(dev->getRow()) / 64.0f)
                             / static_cast<float>(orders);
            furthest = std::max(furthest, juce::jlimit(0.0f, 1.0f, done));
            m_renderProgress.store(progressStart + progressSpan * furthest);
        }

        writer.reset();   // flushes the header

        deliverRender(dest, destUrl, format);
    }

    void HeadlessProcessor::renderTrackerToWav(const juce::URL& destUrl, const RenderFormat format)
    {
        if(!beginTrackerRender())
            return;
        renderTrackerSong(destUrl, format, 0.0f, 1.0f);
        endTrackerRender();
    }

    void HeadlessProcessor::renderTrackerPlaylist(const juce::File& folder, const RenderFormat format)
    {
        auto* dev = getTrackerDevice();
        if(!dev || !beginTrackerRender())
            return;

        // The entries go straight into the device: the module this instance holds, and
        // saves in its state, is put back once the last one is written.
        const auto playlist = m_trackerPlaylist;
        const auto count = playlist.size();
        const int digits = count > 99 ? 3 : 2;
        const juce::String extension = format == RenderFormat::Mp3 ? ".mp3" : ".wav";

        for(size_t i = 0; i < count && !m_renderCancel.load(); ++i)
        {
            const juce::File file{juce::String(playlist[i])};
            juce::MemoryBlock block;
            if(!file.existsAsFile() || !file.loadFileAsData(block) || block.getSize() == 0)
                continue;

            const auto* raw = static_cast<const uint8_t*>(block.getData());
            if(!dev->loadModule(std::vector<uint8_t>(raw, raw + block.getSize())))
                continue;

            const auto name = juce::String(static_cast<int>(i) + 1).paddedLeft('0', digits) + " "
                            + file.getFileNameWithoutExtension() + extension;
            renderTrackerSong(juce::URL(folder.getChildFile(name)), format,
                              static_cast<float>(i) / static_cast<float>(count), 1.0f / static_cast<float>(count));
        }

        if(!m_trackerFileData.empty())
            dev->loadModule(m_trackerFileData);

        endTrackerRender();
    }

    void HeadlessProcessor::resetMidiModule(const uint32_t offset)
    {
        // Nothing is sounding after this, so the meter must not freeze mid-height.
        for(auto& level : m_midiChannelLevels)
            level.store(0, std::memory_order_relaxed);

        // A render must reach the board and nothing else: the routing matrix would also
        // hand these to the controller and out the physical MIDI port.
        const bool direct = m_renderActive.load();
        const auto send = [this, direct](const synthLib::SMidiEvent& ev)
        {
            if(direct) getPlugin().addMidiEvent(ev);
            else       addMidiEvent(ev);
        };

        for(uint8_t ch = 0; ch < 16; ++ch)
        {
            const auto cc = static_cast<uint8_t>(synthLib::M_CONTROLCHANGE | ch);
            send({synthLib::MidiEventSource::Editor, cc, synthLib::M_ALLNOTESOFF, 0, offset});
            send({synthLib::MidiEventSource::Editor, cc, 120, 0, offset});  // all sound off
            send({synthLib::MidiEventSource::Editor, cc, 121, 0, offset});  // reset controllers
            send({synthLib::MidiEventSource::Editor, cc, 7, 100, offset});  // channel volume
            send({synthLib::MidiEventSource::Editor, cc, 11, 127, offset}); // expression
        }

        static constexpr uint8_t gsReset[] =
            {0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7};
        synthLib::SMidiEvent ev(synthLib::MidiEventSource::Editor);
        ev.sysex.assign(std::begin(gsReset), std::end(gsReset));
        ev.offset = offset;
        send(ev);
    }

    void HeadlessProcessor::pollEmu88Params()
    {
        if(!m_paramPool || m_synthType != SynthType::Emu88)
            return;

        // An async boot names the board before the device exists, so the list is either
        // empty or still the previous board's. Either way the model it was read from no
        // longer matches the one now running, and the names are read again.
        const int bootedModel = getEmu88Model();
        if(bootedModel >= 0 && bootedModel != m_emu88NamesModel)
            loadEmu88ToneNames();

        // The part menu and the tone list are driven from the editor, so mirror them
        // into their host parameters to keep automation lanes showing the real state.
        m_paramPool->setNativeSlotValue(ParameterPool::kEmu88PartNative, getEmu88Part(), true, false);
        m_paramPool->setNativeSlotValue(ParameterPool::kEmu88ProgramNative,
                                        juce::jlimit(0, 127, m_currentProgram), true, false);
        // The variation rows in the bank combo and an incoming CC0/CC32 both move these,
        // so the lanes follow the part's real bank.
        const int shownPart = getEmu88Part();
        m_paramPool->setNativeSlotValue(ParameterPool::kEmu88BankMsbNative,
            juce::jlimit(0, 127, m_emu88PartBankMsb[static_cast<size_t>(shownPart)]), true, false);
        m_paramPool->setNativeSlotValue(ParameterPool::kEmu88BankLsbNative,
            juce::jlimit(0, 127, m_emu88PartBankLsb[static_cast<size_t>(shownPart)]), true, false);
        // The transport also moves from the C1/D1 keys and the bank combo, and it stops on
        // its own at the end of a song, so the lane follows it rather than the other way
        // round. Transient: it is not a sound edit and must not be saved or resent.
        m_paramPool->setNativeSlotValue(ParameterPool::kEmu88TransportNative,
                                        isMidiFilePlaying() ? 1 : 0, true, true);

        // A song moved the shown part's variation, or made it a drum part, so what its
        // programs are called changed and the editor reads the list again.
        if(m_emu88ToneListDirty.exchange(false, std::memory_order_acquire))
        {
            loadEmu88ToneNames();
            updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
        }

        // A program change from a MIDI file or external gear moved the cache on the audio
        // thread; mirror every part so the lanes and the tone list follow the board.
        if(m_emu88PartProgramDirty.exchange(false, std::memory_order_acquire))
        {
            const int part = getEmu88Part();
            const int prog = m_emu88PartPrograms[static_cast<size_t>(part)];
            if(prog != m_currentProgram)
            {
                m_currentProgram = prog;
                if(prog >= 0 && prog < static_cast<int>(m_programNames.size()))
                    m_patchName = m_programNames[static_cast<size_t>(prog)];
                updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
            }
        }

        for(size_t p = 0; p < m_emu88PartPrograms.size(); ++p)
        {
            m_paramPool->setNativeSlotValue(ParameterPool::kEmu88PartProgFirst + static_cast<int>(p),
                                            juce::jlimit(0, 127, m_emu88PartPrograms[p]), true, false);
        }
    }

    void HeadlessProcessor::cacheEmu88Names()
    {
        const int model = getEmu88Model();
        // An async boot runs this while the DummyDevice is still installed, so the board
        // it would name does not exist yet. The cache is marked stale and left for the
        // retry in pollEmu88Params, which runs once the device is up.
        if(model < 0)
        {
            m_emu88NamesModel = -1;
            return;
        }
        m_emu88ToneNames.clear();
        m_emu88KitNames.clear();
        m_emu88NamesModel = model;
        const auto m = static_cast<emu88Lib::DeviceModel>(model);
        m_emu88ToneNames = emu88LoadCapitalTones(m);
        m_emu88KitNames  = emu88LoadDrumKits(m);

        // The host caches parameter text when it builds its tree, so the descriptions
        // are rebuilt with this board's names rather than named on demand.
        if(m_paramPool)
            m_paramPool->refreshFor(SynthType::Emu88);
    }

    std::string HeadlessProcessor::getEmu88ProgramName(const int part, const int program) const
    {
        if(program < 0 || part < 0 || part > 15)
            return {};
        if(!isEmu88PartRhythm(part))
        {
            // On a variation the ROM's capital-tone name is the wrong one, so the tone
            // table names the variation the part actually plays.
            const int cc0 = m_emu88PartBankMsb[static_cast<size_t>(part)];
            if(cc0 > 0)
            {
                const auto model = static_cast<emu88Lib::DeviceModel>(getEmu88Model());
                const auto maps  = emu88Maps(model);
                const int  cc32  = m_emu88PartBankLsb[static_cast<size_t>(part)];
                const int  map   = cc32 > 0 ? cc32 : maps.empty() ? 0 : maps.back();
                for(const auto& v : emu88Variations(model, map, program))
                    if(v.cc0 == cc0)
                        return v.name;
            }
        }

        const auto& names = isEmu88PartRhythm(part) ? m_emu88KitNames : m_emu88ToneNames;
        if(program >= static_cast<int>(names.size()))
            return {};
        return names[static_cast<size_t>(program)];
    }

    void HeadlessProcessor::loadEmu88ToneNames()
    {
        const int  model = getEmu88Model();
        const bool drums = isEmu88PartRhythm(getEmu88Part());
        if(model != m_emu88NamesModel || (m_emu88ToneNames.empty() && m_emu88KitNames.empty()))
            cacheEmu88Names();
        m_programNames = drums ? m_emu88KitNames : m_emu88ToneNames;
        // A drum part whose kit table was not recognized still has 128 selectable
        // programs; list them by number rather than hiding the part.
        if(drums && m_programNames.empty())
            m_programNames.assign(128, std::string{});
        m_bankMessages.clear();
        // Each part keeps its own tone, so show the one this part already has rather
        // than resetting the view to 0 while the board still plays the old program.
        const int part = getEmu88Part();
        const int progCount = static_cast<int>(m_programNames.size());
        m_currentProgram = juce::jlimit(0, std::max(0, progCount - 1), m_emu88PartPrograms[static_cast<size_t>(part)]);
        m_patchName = (m_currentProgram < progCount)
            ? m_programNames[static_cast<size_t>(m_currentProgram)] : std::string{};

        // The list is one row per program change, so it names capital tones. The row the
        // part is on names the tone it actually plays, which on a variation is not the
        // capital one.
        if(!drums && m_currentProgram < progCount)
        {
            const auto played = getEmu88ProgramName(part, m_currentProgram);
            if(!played.empty())
            {
                m_programNames[static_cast<size_t>(m_currentProgram)] = played;
                m_patchName = played;
            }
        }
        if(m_programNames.empty() || (drums && m_programNames.front().empty()))
            fprintf(stderr, "[88emu] %s directory not found in ROM for model %d\n", drums ? "drum kit" : "tone", model);
    }

    ayumiLib::Device* HeadlessProcessor::getAyumiDevice() const
    {
        if(m_synthType != SynthType::Ayumi)
            return nullptr;
        return dynamic_cast<ayumiLib::Device*>(m_device.get());
    }

    openB3Lib::Device* HeadlessProcessor::getOpenB3Device() const
    {
        if(m_synthType != SynthType::OpenB3)
            return nullptr;
        return dynamic_cast<openB3Lib::Device*>(m_device.get());
    }


#ifdef CUSTOM
    hosted::Device* HeadlessProcessor::getHostedDevice() const
    {
        // a failed load leaves the previous core's device in place, maybe another hosted plugin
        if(!isHostedCore(m_synthType) || m_editorOnly || m_deviceError != synthLib::DeviceError::None)
            return nullptr;
        return dynamic_cast<hosted::Device*>(m_device.get());
    }

    // the preset by bank folder and file name (MiniD copied the CA-72 banks on its first run), then the session's
    // parameters on top, so edits made after loading the preset are kept
    void HeadlessProcessor::migrateCa72Session(hosted::Device& _dev, const std::vector<uint8_t>& _state, const std::string& _file)
    {
        const juce::File file(juce::String::fromUTF8(_file.c_str()));
        auto& link = _dev.getLink();
        const auto bankName = file.getParentDirectory().getFileName();
        const auto presetName = file.getFileNameWithoutExtension();
        const int banks = _file.empty() ? 0 : link.getBankCount();
        for(int b = 0; b < banks; ++b)
        {
            char name[256] = {};
            link.getBankName(b, name, static_cast<int32_t>(sizeof(name)));
            if(bankName != juce::String::fromUTF8(name))
                continue;
            for(int p = 0, n = link.getPresetCount(b); p < n; ++p)
            {
                link.getPresetName(b, p, name, static_cast<int32_t>(sizeof(name)));
                if(presetName == juce::String::fromUTF8(name))
                {
                    link.loadPreset(b, p);
                    break;
                }
            }
            break;
        }
        _dev.setPluginComponentState(_state);
    }

    // the bank file by name (Nordic 2 copied the N2X banks on its first run), then the session's own dump in the edit buffer
    void HeadlessProcessor::migrateN2xSession(hosted::Device& _dev, const std::vector<uint8_t>& _sysex, const int _program, const std::string& _file)
    {
        const auto stem = juce::File(juce::String(_file)).getFileNameWithoutExtension();
        auto& link = _dev.getLink();
        const int banks = link.getBankCount();
        for(int b = 0; b < banks && stem.isNotEmpty(); ++b)
        {
            char name[256] = {};
            link.getBankName(b, name, static_cast<int32_t>(sizeof(name)));
            if(stem == name)
            {
                link.loadPreset(b, std::max(0, _program));
                break;
            }
        }

        std::vector<std::vector<uint8_t>> dumps;
        for(size_t i = 0; i < _sysex.size(); ++i)
        {
            if(_sysex[i] != 0xf0)
                continue;
            const auto end = std::find(_sysex.begin() + static_cast<std::ptrdiff_t>(i), _sysex.end(), uint8_t(0xf7));
            if(end == _sysex.end())
                break;
            dumps.emplace_back(_sysex.begin() + static_cast<std::ptrdiff_t>(i), end + 1);
            i = static_cast<size_t>(end - _sysex.begin());
        }
        if(dumps.empty())
            return;
        auto dump = dumps[static_cast<size_t>(juce::jlimit(0, static_cast<int>(dumps.size()) - 1, _program))];
        if(dump.size() < 7)
            return;
        // to the edit buffer: slot A, or the edit performance
        const bool performance = dump[4] >= 30 && dump[4] <= 34;
        dump[4] = performance ? 30 : 0;
        dump[5] = 0;
        _dev.queueMidi(dump);
        m_nordic2Dump = std::move(dump);
    }

    // board edits on top of the patch: "id=value", "part:id=value" for parts B-D. A performance dump holds all four
    // parts, so the edits go in its bytes and it goes again, since it may already have played. A single dump holds one:
    // part A the same, the others by parameter message
    void HeadlessProcessor::applyN2xBoardEdits(const std::string& _edits)
    {
        auto* dev = getHostedDevice();
        if(!dev || m_nordic2Dump.size() < 7)
            return;

        // map_n2x.json: patch offset of the sound parameters, performance offset of the slot and performance ones
        static const std::pair<const char*, int> patchParams[] = {
            {"O2Pitch", 0}, {"O2PitchFine", 1}, {"Mix", 2}, {"Cutoff", 3}, {"Resonance", 4}, {"FilterEnvAmount", 5}, {"PW", 6}, {"FmDepth", 7},
            {"FilterEnvA", 8}, {"FilterEnvD", 9}, {"FilterEnvS", 10}, {"FilterEnvR", 11}, {"AmpEnvA", 12}, {"AmpEnvD", 13}, {"AmpEnvS", 14}, {"AmpEnvR", 15},
            {"Portamento", 16}, {"Gain", 17}, {"ModEnvA", 18}, {"ModEnvD", 19}, {"ModEnvLevel", 20}, {"Lfo1Rate", 21}, {"Lfo1Level", 22}, {"Lfo2Rate", 23}, {"ArpRange", 24},
            {"O1Waveform", 50}, {"O2Waveform", 51}, {"Sync", 52}, {"FilterType", 53}, {"O2Keytrack", 54}, {"FilterKeytrack", 55}, {"Lfo1Waveform", 56}, {"Lfo1Dest", 57},
            {"VoiceMode", 58}, {"ModWheelDest", 59}, {"Unison", 60}, {"ModEnvDest", 61}, {"Auto", 62}, {"FilterVelocity", 63}, {"OctaveShift", 64}, {"Lfo2Dest", 65}};
        static const std::pair<const char*, int> perfParams[] = {
            {"SlotChannel", 264}, {"SlotLfo1Sync", 268}, {"SlotLfo2Sync", 272}, {"SlotActive", 324}, {"SlotPressureAmount", 336}, {"SlotPressureDest", 340},
            {"SlotPedalAmount", 344}, {"SlotPedalDest", 348}, {"PerfBendRange", 312}, {"PerfUnisonDetune", 313}, {"PerfSplit", 352}, {"PerfSplitPoint", 353}};
        constexpr int patchSize = 66, syncOffset = 52, distortionParam = 66;

        auto& dump = m_nordic2Dump;
        const bool performance = dump[4] == 30;
        const auto dataByte = [&](const int _at) { return (dump[static_cast<size_t>(6 + 2 * _at)] & 15) | ((dump[static_cast<size_t>(7 + 2 * _at)] & 15) << 4); };
        const auto setByte = [&](const int _at, const int _v)
        {
            if(static_cast<size_t>(8 + 2 * _at) > dump.size())
                return false;
            dump[static_cast<size_t>(6 + 2 * _at)] = static_cast<uint8_t>(_v & 15);
            dump[static_cast<size_t>(7 + 2 * _at)] = static_cast<uint8_t>((_v >> 4) & 15);
            return true;
        };

        bool changed = false;
        for(const auto& record : juce::StringArray::fromTokens(juce::String(_edits), ";", ""))
        {
            const int part = record.containsChar(':') ? juce::jlimit(0, 3, record.upToFirstOccurrenceOf(":", false, false).getIntValue()) : 0;
            const auto entry = record.fromLastOccurrenceOf(":", false, false);
            const auto id = entry.upToFirstOccurrenceOf("=", false, false);
            const int value = entry.fromFirstOccurrenceOf("=", false, false).getIntValue();
            const int base = performance ? part * patchSize : 0;

            if(id == "Distortion")
            {
                if(performance || part == 0)
                    changed |= setByte(base + syncOffset, (dataByte(base + syncOffset) & 15) | ((value != 0 ? 1 : 0) << 4));
                else
                    dev->queueMidi({0xf0, 0x33, 0x0f, 0x04, 0x5e, distortionParam, 0, static_cast<uint8_t>(value != 0 ? 1 : 0), static_cast<uint8_t>(part), 0xf7});
                continue;
            }

            bool found = false;
            for(const auto& [name, offset] : patchParams)
            {
                if(id != name)
                    continue;
                found = true;
                if(performance || part == 0)
                {
                    // Sync shares its byte with Distortion
                    const int v = offset == syncOffset ? (dataByte(base + offset) & 0xf0) | (value & 15) : value;
                    changed |= setByte(base + offset, v);
                }
                else
                    dev->queueMidi({0xf0, 0x33, 0x0f, 0x04, 0x5e, static_cast<uint8_t>(offset), static_cast<uint8_t>((value >> 7) & 0x7f), static_cast<uint8_t>(value & 0x7f), static_cast<uint8_t>(part), 0xf7});
            }
            if(found || !performance)
                continue;

            for(const auto& [name, offset] : perfParams)
                if(id == name)
                {
                    const bool perSlot = offset >= 264 && offset < 312 || offset >= 324 && offset < 352;
                    // the unit stores channel off as 255, the board shows 16
                    const int v = offset == 264 && value >= 16 ? 255 : value;
                    changed |= setByte(offset + (perSlot ? part : 0), v);
                }
        }
        if(changed)
            dev->queueMidi(dump);
    }

    bool HeadlessProcessor::selectHostedPreset(const int bank, const int preset)
    {
        auto* dev = getHostedDevice();
        if(!dev || dev->getLink().loadPreset(bank, preset) != retroHosted::kOk)
            return false;
        pollHostedPreset();
        return true;
    }

    void HeadlessProcessor::rescanHostedPresets()
    {
        auto* dev = getHostedDevice();
        if(!dev)
            return;
        dev->getLink().getBankCount();
        m_programNames.clear();
        pollHostedPreset();
    }

    void HeadlessProcessor::pollHostedPreset()
    {
        auto* dev = getHostedDevice();
        if(!dev)
            return;
        m_registered.store(license::isRegistered(), std::memory_order_relaxed);
        auto& link = dev->getLink();
        char name[256] = {};
        link.getCurrentName(name, static_cast<int32_t>(sizeof(name)));
        int32_t bank = -1, preset = -1;
        link.getCurrentPreset(&bank, &preset);

        // the host's program list is the loaded preset's folder
        bool listed = false;
        if(bank < 0)
        {
            if(m_hostedBank >= 0)
            {
                m_hostedBank = -1;
                m_programNames.clear();
            }
        }
        // files imported in the plugin's own editor change the count
        else if(bank != m_hostedBank || m_programNames.empty()
                || (dev->getPresetFiles() && link.getPresetCount(bank) != static_cast<int>(m_programNames.size())))
        {
            m_hostedBank = bank;
            m_programNames.clear();
            listed = true;
            const int count = link.getPresetCount(bank);
            m_programNames.reserve(static_cast<size_t>(std::max(0, count)));
            for(int i = 0; i < count; ++i)
            {
                char presetName[256] = {};
                link.getPresetName(bank, i, presetName, static_cast<int32_t>(sizeof(presetName)));
                m_programNames.emplace_back(presetName);
            }
        }

        const std::string n(name);
        const int program = std::max(0, static_cast<int>(preset));
        // renamed or saved in the plugin's own editor: only that entry is read again
        if(!listed && bank >= 0 && preset >= 0 && static_cast<size_t>(preset) < m_programNames.size()
           && n != m_patchName && program == m_currentProgram)
        {
            char presetName[256] = {};
            if(link.getPresetName(bank, preset, presetName, static_cast<int32_t>(sizeof(presetName))) == retroHosted::kOk)
                m_programNames[static_cast<size_t>(preset)] = presetName;
        }
        if(n != m_patchName || program != m_currentProgram)
        {
            m_patchName = n;
            m_currentProgram = program;
            // a new preset in the hosted plugin: macro offsets go on again
            if(m_board)
                m_board->notePatchLoaded();
            auto details = juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true);
            // Modubox's knob names follow the patch
            if(m_synthType == SynthType::Modubox)
                details = details.withParameterInfoChanged(true);
            updateHostDisplay(details);
        }
    }
#endif


    void HeadlessProcessor::syncOpenWurliSlots()
    {
        // The program combo edits the engine directly; its CC slots (and the board) follow.
        if(m_isBooting.load()) return;
        auto* ow = getOpenWurliDevice();
        if(!ow || !m_paramPool) return;
        const auto cc = [](const float v) { return static_cast<uint8_t>(juce::roundToInt(juce::jlimit(0.0f, 1.0f, v) * 127.0f)); };
        m_paramPool->setCcFromEditor(7, cc(ow->getVolume()));
        m_paramPool->setCcFromEditor(1, cc(ow->getTremoloDepth()));
        m_paramPool->setCcFromEditor(71, cc(ow->getSpeakerCharacter()));
        m_paramPool->setCcFromEditor(70, ow->getMlpEnabled() ? 127 : 0);
        m_paramPool->setCcFromEditor(75, static_cast<uint8_t>(ow->getVelocityCurve()));
    }

    void HeadlessProcessor::updateFxpProgramList(const std::string& bankFolder)
    {
        std::vector<std::string> paths;
        juce::Array<juce::File> files;
        juce::File(bankFolder).findChildFiles(files, juce::File::findFiles, false, "*.fxp");
        files.sort();
        for(const auto& f : files)
            paths.push_back(f.getFullPathName().toStdString());

        if(auto* b3 = getOpenB3Device())
            b3->setProgramList(std::move(paths));
    }

    void HeadlessProcessor::pollFxpProgramChange()
    {
        int idx = -1;
        std::vector<std::string> list;
        if(auto* b3 = getOpenB3Device())
        {
            idx = b3->takePendingProgramChange();
            if(idx >= 0) list = b3->getProgramList();
        }
        if(idx < 0 || idx >= static_cast<int>(list.size())) return;

        const juce::File f(list[static_cast<size_t>(idx)]);
        loadPresetFromFile(f.getFullPathName().toStdString(),
                           f.getFileNameWithoutExtension().toStdString());
    }

    std::string HeadlessProcessor::saveFxpPreset(const std::string& name)
    {
        const auto clean = juce::File::createLegalFileName(juce::String::fromUTF8(name.c_str())).trim();
        auto* b3 = getOpenB3Device();
        if(!b3 || clean.isEmpty()) return {};

        const auto file = juce::File(getSynthDataFolder(m_synthType))
            .getChildFile("User").getChildFile(clean + ".fxp");
        const auto path = file.getFullPathName().toStdString();
        if(!b3->savePreset(path, clean.toStdString()))
            return {};

        loadPresetFromFile(path, clean.toStdString());
        return path;
    }

    int HeadlessProcessor::getAyumiEngine() const
    {
        auto* dev = getAyumiDevice();
        return dev ? dev->getEngine() : 0;
    }

    void HeadlessProcessor::setAyumiEngine(int isAY)
    {
        if(auto* dev = getAyumiDevice())
            dev->setEngine(isAY);
    }

    void HeadlessProcessor::updateAyumiProgramList(const std::string& bankFolder)
    {
        auto* dev = getAyumiDevice();
        if(!dev) return;

        std::vector<std::string> paths;
        juce::File folder(bankFolder);
        if(folder.isDirectory())
        {
            juce::Array<juce::File> files;
            folder.findChildFiles(files, juce::File::findFiles, false, "*.ay");
            files.sort();
            for(const auto& f : files)
                paths.push_back(f.getFullPathName().toStdString());
        }
        dev->setProgramList(std::move(paths));
    }

    void HeadlessProcessor::pollAyumiProgramChange()
    {
        auto* dev = getAyumiDevice();
        if(!dev) return;

        const int idx = dev->takePendingProgramChange();
        if(idx < 0) return;

        const auto& list = dev->getProgramList();
        if(idx >= static_cast<int>(list.size())) return;

        const juce::File f(list[static_cast<size_t>(idx)]);
        loadPresetFromFile(f.getFullPathName().toStdString(),
                           f.getFileNameWithoutExtension().toStdString());
    }

    bool HeadlessProcessor::loadSoundFile(const std::string& filePath)
    {
        auto* dev = getAkaiDevice();
        if(!dev)
            return false;

        if(!dev->loadSoundFile(filePath))
            return false;

        m_sysexFilePath = filePath;
        m_patchName     = juce::File(filePath).getFileNameWithoutExtension().toStdString();
        m_sysexData.clear();
        m_bankMessages.clear();
        m_bankStride = 1;
        m_akaiIsoMode = false;
        m_akaiIsoPath.clear();
        m_akaiSliceCount = 0;

        // Populate program names from SF2/ZBP presets
        const int presetCount = dev->getPresetCount();
        if(presetCount > 0)
        {
            m_programNames.resize(static_cast<size_t>(presetCount));
            for(int i = 0; i < presetCount; ++i)
                m_programNames[static_cast<size_t>(i)] = dev->getPresetName(i);
            m_bankMessages.resize(static_cast<size_t>(presetCount));
        }
        else
        {
            // Single-file sound (SFZ/WAV): one program entry with filename as name
            m_programNames = { m_patchName };
            m_bankMessages.resize(1);
        }
        m_currentProgram = 0;

        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
        return true;
    }

    bool HeadlessProcessor::loadAkaiIso(const std::string& filePath)
    {
        auto* dev = getAkaiDevice();
        if(!dev)
            return false;

        if(!dev->loadIsoFile(filePath))
            return false;

        m_akaiIsoMode = true;
        m_akaiIsoPath = filePath;
        m_sysexFilePath = filePath;
        m_patchName = dev->getIsoPresetName(0);
        m_sysexData.clear();
        m_bankMessages.clear();
        m_bankStride = 1;

        // Populate program names from ISO
        const int isoCount = dev->getIsoPresetCount();
        m_programNames.resize(static_cast<size_t>(isoCount));
        for(int i = 0; i < isoCount; ++i)
            m_programNames[static_cast<size_t>(i)] = dev->getIsoPresetName(i);
        m_bankMessages.resize(static_cast<size_t>(isoCount));
        m_currentProgram = 0;

        // Clear browse mode when loading ISO
        m_akaiBrowseFolder.clear();
        m_akaiSliceCount = 0;

        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
        return true;
    }

    bool HeadlessProcessor::selectAkaiIsoPreset(int index)
    {
        auto* dev = getAkaiDevice();
        if(!dev || !dev->isIsoLoaded())
            return false;

        if(!dev->selectIsoPreset(index))
            return false;

        m_currentProgram = index;
        if(index >= 0 && index < static_cast<int>(m_programNames.size()))
            m_patchName = m_programNames[static_cast<size_t>(index)];

        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
        return true;
    }

    bool HeadlessProcessor::selectSoundPreset(int index)
    {
        auto* dev = getAkaiDevice();
        if(!dev)
            return false;

        if(!dev->selectPreset(index))
            return false;

        m_currentProgram = index;
        if(index >= 0 && index < static_cast<int>(m_programNames.size()))
            m_patchName = m_programNames[static_cast<size_t>(index)];

        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
        return true;
    }

    // ── Preset export ────────────────────────────────────────────────────────────

    // Write a name into an N2X sysex message using the Aura extension.
    // For non-N2X synths the buffer is returned unchanged.
    static synthLib::SysexBuffer embedName(SynthType type,
                                           const synthLib::SysexBuffer& msg,
                                           const std::string& name)
    {
        if(type == SynthType::NordN2X && !name.empty() &&
           (n2x::State::isSingleDump(msg) || n2x::State::isMultiDump(msg)))
            return n2x::State::writePatchName(msg, name);
        return msg;
    }

    bool HeadlessProcessor::exportCurrentPresetToFile(const std::string& destPath) const
    {
        if(m_bankMessages.empty())
            return false;

        const int progCount = getProgramCount();
        if(m_currentProgram < 0 || m_currentProgram >= progCount)
            return false;

        const int rawIdx = m_currentProgram * m_bankStride;
        const auto& msg = m_bankMessages[static_cast<size_t>(rawIdx)];

        const std::string name = (m_currentProgram < static_cast<int>(m_programNames.size()))
            ? m_programNames[static_cast<size_t>(m_currentProgram)]
            : m_patchName;

        const auto out = embedName(m_synthType, msg, name);

        std::ofstream f(destPath, std::ios::binary | std::ios::trunc);
        if(!f.is_open())
        {
            fprintf(stderr, "[Retromulator] Cannot write preset: %s\n", destPath.c_str());
            return false;
        }
        f.write(reinterpret_cast<const char*>(out.data()),
                static_cast<std::streamsize>(out.size()));
        return f.good();
    }

    bool HeadlessProcessor::exportCurrentBankToFile(const std::string& destPath) const
    {
        if(m_bankMessages.empty())
            return false;

        std::ofstream f(destPath, std::ios::binary | std::ios::trunc);
        if(!f.is_open())
        {
            fprintf(stderr, "[Retromulator] Cannot write bank: %s\n", destPath.c_str());
            return false;
        }

        const int progCount = getProgramCount();
        for(int p = 0; p < progCount; ++p)
        {
            const std::string name = (p < static_cast<int>(m_programNames.size()))
                ? m_programNames[static_cast<size_t>(p)]
                : std::string{};

            for(int s = 0; s < m_bankStride; ++s)
            {
                const auto& msg = m_bankMessages[static_cast<size_t>(p * m_bankStride + s)];
                // Only embed name in the first sub-message of each stride (the main patch data)
                const auto out = (s == 0) ? embedName(m_synthType, msg, name) : msg;
                f.write(reinterpret_cast<const char*>(out.data()),
                        static_cast<std::streamsize>(out.size()));
            }
        }
        return f.good();
    }

    // ── Virus bank conversion export ────────────────────────────────────────────

    int HeadlessProcessor::exportConvertedVirusBank(const std::string& destPath, char targetVersion) const
    {
#ifdef CUSTOM
        if(m_bankMessages.empty())
            return -1;

        if(m_synthType != SynthType::VirusABC && m_synthType != SynthType::VirusTI)
            return -1;

        virusLib::PresetVersion target;
        switch(targetVersion)
        {
        case 'A': case 'a': target = virusLib::A; break;
        case 'B': case 'b': target = virusLib::B; break;
        case 'C': case 'c': target = virusLib::C; break;
        default: return -1;
        }

        // Make a mutable copy of the bank messages
        auto messages = m_bankMessages;
        const int converted = virusLib::PresetConverter::convertSysexBank(messages, target);

        // Write the converted bank to disk
        std::ofstream f(destPath, std::ios::binary | std::ios::trunc);
        if(!f.is_open())
            return -1;

        for(const auto& msg : messages)
            f.write(reinterpret_cast<const char*>(msg.data()),
                    static_cast<std::streamsize>(msg.size()));

        return f.good() ? converted : -1;
#else
        (void)destPath; (void)targetVersion;
        return -1;
#endif
    }

    // ── Track program changes so cached per-part programs follow the board ──

    void HeadlessProcessor::audioWorkgroupContextChanged(const juce::AudioWorkgroup& _wg)
    {
        {
            const juce::SpinLock::ScopedLockType sl(m_audioWorkgroupLock);
            m_audioWorkgroup = _wg;
        }
#ifdef CUSTOM
        if(m_rackHost)
            m_rackHost->setAudioWorkgroup(_wg);
#endif
    }

    void HeadlessProcessor::suspendCore(const bool suspend)
    {
        if(suspend)
        {
            // the lock waits out a block already inside the core
            const juce::ScopedLock sl(m_coreLock);
            m_coreSuspended.fetch_add(1, std::memory_order_acq_rel);
            return;
        }
        int n = m_coreSuspended.load();
        while(n > 0 && !m_coreSuspended.compare_exchange_weak(n, n - 1))
        {
        }
    }

    void HeadlessProcessor::setStandaloneBpm(const double bpm)
    {
        if(!m_transport)
            return;
        m_transport->setBpm(bpm);
        writeSettingsDouble("standaloneBpm", m_transport->getBpm());
    }

    void HeadlessProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
    {
        if(m_transport)
            m_transport->process(midi, buffer.getNumSamples(), getSampleRate());
        // a core change, boot or offline render holds the core: only this rack goes silent
        const juce::ScopedTryLock coreLock(m_coreLock);
#ifdef RETRO_FREEZE
        // checked under the lock: the freeze thread takes it once after setting the flag
        if(m_freezeLive.load(std::memory_order_acquire))
        {
            buffer.clear();
            midi.clear();
            return;
        }
#endif
#ifdef RETRO_FREEZE
        if(m_frozen.load(std::memory_order_acquire))
        {
#ifdef RETRO_MACROS
            // only the master fx chain still plays: macro cells on it keep working
            if(m_macros && !m_rackChild)
                m_macros->process(midi, buffer.getNumSamples(), true);
#endif
            const juce::SpinLock::ScopedTryLockType fl(m_frozenLock);
            if(fl.isLocked() && m_frozenPlayer)
                m_frozenPlayer->process(buffer, midi);
            else
                buffer.clear();
            m_fxChain->process(buffer, midi, getPlayHead());
            midi.clear();
            return;
        }
        if(m_frozenNotesOff.exchange(false))
            for(int ch = 1; ch <= 16; ++ch)
                midi.addEvent(juce::MidiMessage::allNotesOff(ch), 0);
#endif
        const bool coreRuns = coreLock.isLocked() && m_coreSuspended.load(std::memory_order_acquire) == 0;

#ifdef CUSTOM
        if(coreRuns && m_synthType == SynthType::Discovery && isNonRealtime() && !m_registered.load(std::memory_order_relaxed))
        {
            buffer.clear();
            midi.clear();
            return;
        }
#endif

#ifdef RETRO_MACROS
        if(m_macros && !m_rackChild)
            m_macros->process(midi, buffer.getNumSamples(), false);
#endif
        processChain(buffer, midi, coreRuns, getPlayHead(), isNonRealtime());
    }

#ifdef RETRO_MACROS
    bool HeadlessProcessor::pushMacroMidi(const uint8_t* data, const size_t size, const SynthType core)
    {
        const auto head = m_macroMidiHead.load(std::memory_order_relaxed);
        if(size == 0 || size > sizeof(MacroMidi::data) || head - m_macroMidiTail.load(std::memory_order_acquire) >= m_macroMidi.size())
            return false;
        auto& e = m_macroMidi[head % m_macroMidi.size()];
        std::memcpy(e.data, data, size);
        e.size = static_cast<uint8_t>(size);
        e.core = core;
        m_macroMidiHead.store(head + 1, std::memory_order_release);
        return true;
    }

    void HeadlessProcessor::drainMacroMidi(juce::MidiBuffer& midi)
    {
        auto tail = m_macroMidiTail.load(std::memory_order_relaxed);
        const auto head = m_macroMidiHead.load(std::memory_order_acquire);
        for(; tail != head; ++tail)
        {
            // queued for a core this rack no longer runs: dropped
            const auto& e = m_macroMidi[tail % m_macroMidi.size()];
            if(e.core == m_synthType)
                midi.addEvent(e.data, e.size, 0);
        }
        m_macroMidiTail.store(tail, std::memory_order_release);
    }

    bool HeadlessProcessor::isFrozenNow() const
    {
#ifdef RETRO_FREEZE
        return (m_rackOwner ? m_rackOwner : this)->m_frozen.load(std::memory_order_acquire);
#else
        return false;
#endif
    }
#endif

    void HeadlessProcessor::processChain(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, const bool coreRuns,
                                         juce::AudioPlayHead* playHead, const bool nonRealtime, const bool masterFx)
    {
#ifdef CUSTOM
        // a hosted plugin's tempo sync follows the host
        if(coreRuns && isHostedCore(m_synthType))
            if(auto* dev = getHostedDevice())
                dev->setHostPlayHead(playHead);

        // children get the block as the host sent it, before rack 0 filters or consumes MIDI
        const bool racks = !m_rackChild && m_rackHost->isActive();
        if(racks)
        {
            m_rackHost->setNonRealtime(nonRealtime);
            m_rackHost->beginBlock(buffer, midi, buffer.getNumSamples(), playHead);
            m_rackHost->filterOwnerMidi(midi);
        }
#else
        juce::ignoreUnused(playHead, nonRealtime, masterFx);
#endif

        if(coreRuns)
            processCore(buffer, midi);
        else
        {
            buffer.clear();
            midi.clear();
        }

#ifdef CUSTOM
        if(racks)
            m_rackHost->endBlock(buffer, midi);
        if(masterFx)
            m_fxChain->process(buffer, midi, playHead);
        // a child's None core would pass its input on to the owner's MIDI out
        if(m_rackChild && coreRuns && m_synthType == SynthType::None)
            midi.clear();
        if(coreRuns && m_midiInParser)
            m_midiInParser->appendEcho(midi);
#endif
    }

    void HeadlessProcessor::processCore(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
    {

        if(m_synthType == SynthType::Emu88)
        {
            // A MIDI file or external gear can set every part's tone, so the cached
            // programs follow the board rather than drifting out of sync with it.
            for(const auto meta : midi)
            {
                const auto m = meta.getMessage();
                if(m.isProgramChange())
                    onEmu88ProgramChange(m.getChannel() - 1, m.getProgramChangeNumber());
                else if(m.isController() && (m.getControllerNumber() == 0 || m.getControllerNumber() == 32))
                    onEmu88BankSelect(m.getChannel() - 1, m.getControllerNumber(), m.getControllerValue());
                else if(m.isSysEx())
                {
                    const auto* d = m.getSysExData();
                    // getSysExData omits the F0 and F7 the parser expects.
                    std::vector<uint8_t> sx;
                    sx.reserve(static_cast<size_t>(m.getSysExDataSize()) + 2);
                    sx.push_back(0xf0);
                    sx.insert(sx.end(), d, d + m.getSysExDataSize());
                    sx.push_back(0xf7);
                    onEmu88Sysex(sx);
                }
            }

            // C1 and D1 start and stop the loaded song, C#1 and D#1 step a playlist. They
            // are consumed here so they never reach the board, which would sound a note
            // under the transport.
            if(hasMidiFile())
            {
                const bool playlist = m_midiPlaylistActive.load();
                juce::MidiBuffer kept;
                for(const auto meta : midi)
                {
                    const auto m = meta.getMessage();
                    const int note = m.isNoteOnOrOff() ? m.getNoteNumber() : -1;
                    if(note == kMidiPlayNote || note == kMidiStopNote
                       || (playlist && (note == kMidiPrevNote || note == kMidiNextNote)))
                    {
                        if(m.isNoteOn())
                        {
                            if(note == kMidiPlayNote)      playMidiFile();
                            else if(note == kMidiStopNote) stopMidiFile();
                            else                           m_midiPlaylistStep.store(note == kMidiPrevNote ? -1 : +1);
                        }
                        continue;
                    }
                    kept.addEvent(m, meta.samplePosition);
                }
                midi.swapWith(kept);
            }

            processDemoSequence(static_cast<uint32_t>(buffer.getNumSamples()), getSampleRate());
            processMidiFile(static_cast<uint32_t>(buffer.getNumSamples()), getSampleRate());
        }
        else if(m_synthType == SynthType::Matrix)
            filterMatrixProgramChanges(midi);

        bool trackerLoopKey = false;
        if(m_synthType == SynthType::Trackermeister)
        {
            for(const auto meta : midi)
            {
                const auto m = meta.getMessage();
                if(m.isNoteOn() && (m.getNoteNumber() == trackerLib::Device::kLoopInNote
                                    || m.getNoteNumber() == trackerLib::Device::kLoopOutNote))
                    trackerLoopKey = true;
            }
        }

        // Runs for every core, and from the audio path rather than a host callback that
        // only fires when a playhead offers a BPM.
        processDeferredResend();

#ifdef CUSTOM
        if(m_midiInParser)
            m_midiInParser->process(midi);
#endif
#ifdef RETRO_MACROS
        // after the parser: macro moves must not read as board edits
        drainMacroMidi(midi);
#endif

#ifdef CUSTOM
        // the effect chain runs on the core's output, or on None on the audio input
        if(m_synthType == SynthType::None)
        {
            for(int c = getTotalNumInputChannels(); c < buffer.getNumChannels(); ++c)
                buffer.clear(c, 0, buffer.getNumSamples());
        }
#ifdef RETRO_FREEZE
        else if(m_freezeLive.load(std::memory_order_relaxed))
            processFreezeCore(buffer, midi);
#endif
        else
            Processor::processBlock(buffer, midi);
#else
        Processor::processBlock(buffer, midi);
#endif

        if(trackerLoopKey && m_coreAsync)
            m_coreAsync->triggerAsyncUpdate();
    }

#ifdef CUSTOM
    void HeadlessProcessor::prepareToPlay(const double sampleRate, const int maximumExpectedSamplesPerBlock)
    {
#ifdef RETRO_FREEZE
        stopFreezeThread();
#endif
        Processor::prepareToPlay(sampleRate, maximumExpectedSamplesPerBlock);
        m_fxChain->prepare(sampleRate, maximumExpectedSamplesPerBlock);
        m_rackHost->prepare(sampleRate, maximumExpectedSamplesPerBlock);
#ifdef RETRO_MACROS
        if(m_macros && !m_rackChild && juce::MessageManager::existsAndIsCurrentThread())
            m_macros->refresh();
#endif
#ifdef RETRO_FREEZE
        {
            const juce::SpinLock::ScopedLockType sl(m_frozenLock);
            if(m_frozenPlayer)
                m_frozenPlayer->prepare(sampleRate, m_frozenPlayer->getDelaySeconds());
        }
#endif
    }

    void HeadlessProcessor::releaseResources()
    {
#ifdef RETRO_FREEZE
        stopFreezeThread();
#endif
        m_fxChain->release();
        Processor::releaseResources();
        m_rackHost->release();
    }

    void HeadlessProcessor::updateLatencySamples()
    {
        // as Processor::updateLatencySamples, but the host hears only the total
        const int core = static_cast<int>(getProperties().isSynth ? getPlugin().getLatencyMidiToOutput()
                                                                  : getPlugin().getLatencyInputToOutput());
        m_coreLatencySamples.store(core, std::memory_order_relaxed);
        int total = core;
        if(!m_rackChild && m_rackHost)
        {
            m_rackHost->refreshLatency();
            if(m_rackHost->getNumRacks() > 1)
                total = std::max(core, m_rackHost->getAlignedLatencySamples());
        }
        total += m_fxChain->getLatencySamples();
        setLatencySamples(total);
    }

    void HeadlessProcessor::restoreRacks(std::vector<uint8_t>&& racks)
    {
        bool pending = false;
        {
            const std::lock_guard<std::mutex> lock(m_pendingRacksLock);
            pending = m_racksPending;
        }
        // a session without racks leaves none behind, and costs nothing when there are none
        if(racks.empty() && !pending && !m_rackHost->isActive())
            return;

        if(juce::MessageManager::existsAndIsCurrentThread())
        {
            {
                const std::lock_guard<std::mutex> lock(m_pendingRacksLock);
                m_racksPending = false;
                m_pendingRacks.clear();
                ++m_racksSeq;
            }
            m_rackHost->setState(racks);
            return;
        }

        // getStateInformation saves the pending racks until the message thread applies them
        uint32_t seq = 0;
        {
            const std::lock_guard<std::mutex> lock(m_pendingRacksLock);
            m_pendingRacks = std::move(racks);
            m_racksPending = true;
            seq = ++m_racksSeq;
        }
        juce::MessageManager::callAsync([this, alive = std::weak_ptr<bool>(m_rackAlive), seq]
        {
            if(!alive.lock())
                return;
            std::vector<uint8_t> state;
            {
                const std::lock_guard<std::mutex> lock(m_pendingRacksLock);
                if(!m_racksPending || m_racksSeq != seq)
                    return;
                state = m_pendingRacks;
            }
            m_rackHost->setState(state);
            const std::lock_guard<std::mutex> lock(m_pendingRacksLock);
            if(m_racksSeq == seq)
            {
                m_racksPending = false;
                m_pendingRacks.clear();
            }
        });
    }

    void HeadlessProcessor::updateRackLatency()
    {
        updateLatencySamples();
    }

    void HeadlessProcessor::refreshFxLatency()
    {
        m_fxChain->refreshLatency();
        updateLatencySamples();
    }
#endif

    // ── Deferred resend (pre-audio guard + boot delay) ─────────────────────────

    void HeadlessProcessor::processDeferredResend()
    {
        // Resend the current bank message after the DSP is ready.
        // Three cases arm m_pendingResend:
        //   1. AU XPC: prepareToPlay not yet called when UI fires sendBankMessage.
        //   2. JE-8086: firmware silently discards MIDI in the first ~0.14s of emulation.
        //   3. 88emu: a board switch reboots the core, and the parts have to be replayed
        //      once it is up.
        if(m_pendingResend.load())
        {
            if(--m_resendBlocksRemaining <= 0)
            {
                m_pendingResend.store(false);
                m_deviceBooted = true;  // boot delay done; no more auto-resends
                if(m_currentProgram >= 0 && m_currentProgram < getProgramCount())
                    sendBankMessage(m_currentProgram);
                // 88emu keeps a program per part, and the board only accepts them once
                // it is up, so the replay waits for this tick rather than boot time.
                if(m_pendingEmu88PartResend.exchange(false))
                    sendEmu88PartPrograms();
                // Re-apply host parameter edits the bank message just overwrote.
                if(m_paramPool)
                    m_paramPool->resendTouched();
#ifdef CUSTOM
                // queued after the board's own applyDump call from sendBankMessage
                juce::MessageManager::callAsync([this] { m_board->resendEdits(); });
#endif
            }
        }
    }

    // ── Editor ────────────────────────────────────────────────────────────────

    juce::AudioProcessorEditor* HeadlessProcessor::createEditor()
    {
#ifdef CUSTOM
        return new RetroEditor(*this);
#else
        return new BasicEditor(*this);
#endif
    }

    // ── pluginLib::Processor pure virtuals ────────────────────────────────────

    synthLib::Device* HeadlessProcessor::createDevice()
    {
        if(m_synthType == SynthType::None)
            throw synthLib::DeviceException(synthLib::DeviceError::FirmwareMissing, "No synth selected");

        // The restored board applies to this boot only: once it is consumed a later
        // switch from the editor goes through SynthFactory's shared value as before.
        const int model = m_restoredEmu88Model;
        m_restoredEmu88Model = -1;

        // Let DeviceException propagate — caller (rebootDevice or getPlugin) handles it.
        auto* dev = SynthFactory::create(m_synthType, m_romPath, model);
        if(m_synthType == SynthType::DX7)
            applyDx7Controllers(dev);
        return dev;
    }

    pluginLib::Controller* HeadlessProcessor::createController()
    {
        return new MinimalController(*this);
    }

    // ── State persistence ─────────────────────────────────────────────────────
    //
    // Format (all little-endian int32 lengths):
    //   [synthType:int32]
    //   [romPathLen:int32][romPath:chars]
    //   [sysexFilePathLen:int32][sysexFilePath:chars]
    //   [patchNameLen:int32][patchName:chars]
    //   [sysexDataLen:int32][sysexData:bytes]

    static void appendInt32(juce::MemoryBlock& out, int32_t v)
    {
        out.append(&v, sizeof(v));
    }

    static void appendString(juce::MemoryBlock& out, const std::string& s)
    {
        const int32_t len = static_cast<int32_t>(s.size());
        out.append(&len, sizeof(len));
        if(len > 0)
            out.append(s.data(), static_cast<size_t>(len));
    }

    static void appendBytes(juce::MemoryBlock& out, const std::vector<uint8_t>& v)
    {
        const int32_t len = static_cast<int32_t>(v.size());
        out.append(&len, sizeof(len));
        if(len > 0)
            out.append(v.data(), static_cast<size_t>(len));
    }

    // "E88P": 88emu per-part program block appended after the params block.
    static constexpr int32_t kEmu88PartsMagic = 0x50383845;
    // "E88B": 88emu per-part variation banks, appended after the per-part program block.
    static constexpr int32_t kEmu88BanksMagic = 0x42383845;
    // "E88R": 88emu per-part rhythm assignment, appended after the bank block.
    static constexpr int32_t kEmu88RhythmMagic = 0x52383845;
    // "E88M": the loaded MIDI song, appended after the per-part block.
    static constexpr int32_t kEmu88MidiMagic = 0x4D383845;
    // "E88L": the MIDI playlist (options, index, count, full paths). 1 = stop at end, 2 = shuffle.
    static constexpr int32_t kEmu88PlaylistMagic = 0x4C383845;
    // "TRKM": the Trackermeister module (name, tempo sync, bytes).
    static constexpr int32_t kTrackerMagic = 0x4D4B5254;
    // "TRKP": the playlist that module came from (index, count, full paths).
    static constexpr int32_t kTrackerPlaylistMagic = 0x504B5254;
    // "TRKO": tracker options, a bit field. 1 = stop at end, 2 = shuffle.
    static constexpr int32_t kTrackerOptionsMagic = 0x4F4B5254;
    static constexpr int32_t kMatrixLfoSyncMagic = 0x534C584D;   // 'MXLS'
    static constexpr int32_t kMatrixCoreMagic = 0x5343584D;      // 'MXCS'
    static constexpr int32_t kMatrixLastSyncMagic = 0x4C4C584D;  // 'MXLL'
    static constexpr int32_t kDx7CtrlMagic = 0x43375844;         // 'DX7C'
    static constexpr int32_t kSlotLinksMagic = 0x4B4E4C53;       // 'SLNK'
    static constexpr int32_t kBoardEditsMagic = 0x54444542;      // 'BEDT'
    static constexpr int32_t kFxChainMagic = 0x48435846;         // 'FXCH'
    static constexpr int32_t kRacksTailMagic = 0x30534B52;       // 'RKS0', unreleased builds after 2.2.1
    static constexpr int32_t kRacksMagic = 0x31534B52;           // 'RKS1'
#ifdef RETRO_FREEZE
    static constexpr int32_t kFrozenMagic = 0x315A5246;          // 'FRZ1'
#endif
#ifdef RETRO_MACROS
    static constexpr int32_t kMacrosMagic = 0x5243414D;          // 'MACR'
#endif
    // "E88D": the board. Written last, and read back from the tail before the device is
    // created, so the boot picks the right one without parsing the blocks in between.
    static constexpr int32_t kEmu88BoardMagic = 0x44383845;

    void HeadlessProcessor::getStateInformation(juce::MemoryBlock& destData)
    {
        destData.setSize(0);
        appendInt32 (destData, static_cast<int32_t>(m_synthType));
        appendString(destData, m_romPath);
        appendString(destData, m_sysexFilePath);
        appendString(destData, m_patchName);

        // Akai S1000: no embedded sysex data — always loads from file path
        if(m_synthType == SynthType::AkaiS1000)
        {
            std::vector<uint8_t> empty;
            appendBytes(destData, empty);
        }
#ifdef CUSTOM
        // OPL: the hosted plugin's own state takes the sysex slot
        else if(isHostedCore(m_synthType) && !m_editorOnly)
        {
            std::vector<uint8_t> chunk;
            if(auto* dev = getHostedDevice())
                dev->getPluginState(chunk);
            appendBytes(destData, chunk);
        }
#endif
        else
        {
            appendBytes(destData, m_sysexData);
        }

        appendInt32 (destData, static_cast<int32_t>(m_currentProgram));
        appendInt32 (destData, static_cast<int32_t>(m_savedEditorWidth));
        appendInt32 (destData, static_cast<int32_t>(m_savedEditorHeight));

        // OpenWurli: save full device state blob (volume, tremolo, speaker, mlp, velCurve)
        if(m_synthType == SynthType::OpenWurli)
        {
            std::vector<uint8_t> owState;
            if(auto* ow = const_cast<openWurliLib::Device*>(getOpenWurliDevice()))
                ow->getState(owState, synthLib::StateTypeGlobal);
            appendBytes(destData, owState);
        }

        // Ayumi: save full device state blob (engine + CC1..CC11 + patch name) so
        // live CC edits and the chip variant are recalled on reload.
        if(m_synthType == SynthType::Ayumi)
        {
            std::vector<uint8_t> ayState;
            if(auto* dev = getAyumiDevice())
                dev->getState(ayState, synthLib::StateTypeGlobal);
            appendBytes(destData, ayState);
        }

        // OpenB3: every parameter, so edits made after loading the preset are recalled
        if(m_synthType == SynthType::OpenB3)
        {
            std::vector<uint8_t> b3State;
            if(auto* dev = getOpenB3Device())
                dev->getState(b3State, synthLib::StateTypeGlobal);
            appendBytes(destData, b3State);
        }

        // Core 16 had the CA-72 core's parameters here; MiniD's state takes the sysex slot, the record stays empty
        // so the layout is the same
        if(m_synthType == SynthType::CA72)
            appendBytes(destData, std::vector<uint8_t>());

        // Akai browse folder path (optional, backwards compatible)
        appendString(destData, m_akaiBrowseFolder);

        // Akai extended state: fixed block of 16 int32s for future expansion.
        // [0] = auto-slice count (0=root, 4/8/16/32)
        // [1] = global tuning in cents (CC20)
        // [2] = ISO mode flag (1=ISO loaded, 0=normal)
        // [3..15] = reserved (zero)
        static constexpr int kAkaiReservedSlots = 16;
        auto* akaiDev = getAkaiDevice();
        appendInt32(destData, static_cast<int32_t>(kAkaiReservedSlots));                    // slot count
        appendInt32(destData, static_cast<int32_t>(m_akaiSliceCount));                      // [0]
        appendInt32(destData, static_cast<int32_t>(akaiDev ? akaiDev->getTuneCents() : 0)); // [1]
        appendInt32(destData, static_cast<int32_t>(m_akaiIsoMode ? 1 : 0));                 // [2]
        for(int i = 3; i < kAkaiReservedSlots; ++i)
            appendInt32(destData, 0);                                                        // [3..15]

        // Host parameter slots edited since the last program change:
        // ['PRMS':int32][count:int32][(slot:u8, value:u8) * count]
        static constexpr int32_t kParamsMagic = 0x534d5250; // "PRMS"
        std::vector<uint8_t> slotBytes;
        if(m_paramPool)
        {
            for(const auto& [slot, value] : m_paramPool->getTouchedValues())
            {
                slotBytes.push_back(slot);
                slotBytes.push_back(value);
            }
        }
        appendInt32(destData, kParamsMagic);
        appendInt32(destData, static_cast<int32_t>(slotBytes.size() / 2));
        if(!slotBytes.empty())
            destData.append(slotBytes.data(), slotBytes.size());

        // 88emu per-part programs and the edited part:
        // ['E88P':int32][count:int32][program:int32 * count][part:int32]
        if(m_synthType == SynthType::Emu88)
        {
            appendInt32(destData, kEmu88PartsMagic);
            appendInt32(destData, static_cast<int32_t>(m_emu88PartPrograms.size()));
            for(const int prog : m_emu88PartPrograms)
                appendInt32(destData, static_cast<int32_t>(prog));
            appendInt32(destData, static_cast<int32_t>(getEmu88Part()));
        }

        // 88emu per-part variation banks, in their own block so a session written before
        // they were saved still loads:
        // ['E88B':int32][count:int32][msb:int32 * count][lsb:int32 * count]
        if(m_synthType == SynthType::Emu88)
        {
            appendInt32(destData, kEmu88BanksMagic);
            appendInt32(destData, static_cast<int32_t>(m_emu88PartBankMsb.size()));
            for(const int msb : m_emu88PartBankMsb)
                appendInt32(destData, static_cast<int32_t>(msb));
            for(const int lsb : m_emu88PartBankLsb)
                appendInt32(destData, static_cast<int32_t>(lsb));
        }

        // 88emu per-part rhythm assignment, so a part a song turned into a drum part
        // comes back as one:
        // ['E88R':int32][count:int32][rhythm:int32 * count]
        if(m_synthType == SynthType::Emu88)
        {
            appendInt32(destData, kEmu88RhythmMagic);
            appendInt32(destData, static_cast<int32_t>(m_emu88PartRhythm.size()));
            for(const int r : m_emu88PartRhythm)
                appendInt32(destData, static_cast<int32_t>(r));
        }

        // Loaded MIDI song, so it travels with the session:
        // ['E88M':int32][nameLen:int32][name][dataLen:int32][data]
        if(m_synthType == SynthType::Emu88 && !m_midiFileData.empty())
        {
            appendInt32(destData, kEmu88MidiMagic);
            appendInt32(destData, static_cast<int32_t>(m_midiFileName.size()));
            if(!m_midiFileName.empty())
                destData.append(m_midiFileName.data(), m_midiFileName.size());
            appendInt32(destData, static_cast<int32_t>(m_midiFileData.size()));
            destData.append(m_midiFileData.data(), m_midiFileData.size());
        }

        // ['E88L':int32][options:int32][index:int32][count:int32][path * count]
        if(m_synthType == SynthType::Emu88)
        {
            appendInt32(destData, kEmu88PlaylistMagic);
            appendInt32(destData, (m_midiStopAtEnd ? 1 : 0) | (m_midiShuffle ? 2 : 0));
            appendInt32(destData, static_cast<int32_t>(m_midiPlaylistIndex));
            appendInt32(destData, static_cast<int32_t>(m_midiPlaylist.size()));
            for(const auto& path : m_midiPlaylist)
                appendString(destData, path);
        }

        // ['TRKM':int32][nameLen:int32][name][sync:int32][dataLen:int32][data]
        if(m_synthType == SynthType::Trackermeister)
        {
            appendInt32(destData, kTrackerMagic);
            appendInt32(destData, static_cast<int32_t>(m_trackerFileName.size()));
            if(!m_trackerFileName.empty())
                destData.append(m_trackerFileName.data(), m_trackerFileName.size());
            appendInt32(destData, m_trackerTempoSync ? 1 : 0);
            appendInt32(destData, static_cast<int32_t>(m_trackerFileData.size()));
            if(!m_trackerFileData.empty())
                destData.append(m_trackerFileData.data(), m_trackerFileData.size());

            appendInt32(destData, kTrackerPlaylistMagic);
            appendInt32(destData, static_cast<int32_t>(m_trackerPlaylistIndex));
            appendInt32(destData, static_cast<int32_t>(m_trackerPlaylist.size()));
            for(const auto& path : m_trackerPlaylist)
                appendString(destData, path);

            appendInt32(destData, kTrackerOptionsMagic);
            // 4 is "jump at once", so sessions from before the option keep waiting
            appendInt32(destData, (m_trackerStopAtEnd ? 1 : 0) | (m_trackerShuffle ? 2 : 0)
                                  | (m_trackerWaitPatternEnd ? 0 : 4));
        }

#ifdef CUSTOM
        // ['SLNK':int32][links:string] host parameters relinked to board parameters, so a
        // project keeps its own automation targets. Before the tail blocks, which are read
        // from the end.
        if(nordic2Hosted && m_synthType == SynthType::NordN2X)
        {
            // Board is gone from this core: a migrated session keeps the relinks its automation was written against
            if(!m_nordic2Links.empty())
            {
                appendInt32(destData, kSlotLinksMagic);
                appendString(destData, m_nordic2Links);
            }
        }
        else if(m_board && m_board->map())
        {
            appendInt32(destData, kSlotLinksMagic);
            appendString(destData, board::slotLinkRecords(*m_board));

            // ['BEDT':int32][edits:string] board edits made on top of the loaded patch
            const auto edits = m_board->editRecords();
            if(!edits.empty())
            {
                appendInt32(destData, kBoardEditsMagic);
                appendString(destData, edits);
            }
        }

        // ['RKS1':int32][length:int32][racks]. Last of the blocks read from the front, so
        // 2.2.1 and earlier stop before it and still find the tail blocks below.
        if(!m_rackChild)
        {
            std::vector<uint8_t> racks;
            bool pending = false;
            {
                const std::lock_guard<std::mutex> lock(m_pendingRacksLock);
                if(m_racksPending)
                {
                    racks = m_pendingRacks;
                    pending = true;
                }
            }
            if(!pending && m_rackHost->isActive())
                m_rackHost->getState(racks);
            if(!racks.empty())
            {
                appendInt32(destData, kRacksMagic);
                appendInt32(destData, static_cast<int32_t>(racks.size()));
                destData.append(racks.data(), racks.size());
            }
        }
#ifdef RETRO_FREEZE
        // ['FRZ1':int32][zbp path:string][delay us:int32] after the racks: nothing older reads that far
        if(!m_rackChild && m_frozen.load())
        {
            std::string path;
            int32_t delayUs = 0;
            {
                const juce::SpinLock::ScopedLockType sl(m_frozenLock);
                if(m_frozenPlayer)
                {
                    path = m_frozenPlayer->getFile().getFullPathName().toStdString();
                    delayUs = static_cast<int32_t>(std::lround(m_frozenPlayer->getDelaySeconds() * 1.0e6));
                }
            }
            if(!path.empty())
            {
                appendInt32(destData, kFrozenMagic);
                appendString(destData, path);
                appendInt32(destData, delayUs);
            }
        }
#endif
#ifdef RETRO_MACROS
        // ['MACR':int32][xml:bytes] after the racks and freeze: nothing older reads that far
        if(m_macros && !m_rackChild)
        {
            std::vector<uint8_t> macros;
            m_macros->getState(macros);
            appendInt32(destData, kMacrosMagic);
            appendBytes(destData, macros);
        }
#endif
#endif

        // ['MXLL':int32][lfo1 last division:int32][lfo2 last division:int32]
        // [core state][length:int32]['MXCS':int32]['MXLS':int32][lfo1 division:int32][lfo2 division:int32]
        // Sessions before the clean core end with the MXLS block alone
        if(m_synthType == SynthType::Matrix)
        {
            appendInt32(destData, kMatrixLastSyncMagic);
            appendInt32(destData, m_matrixLfoLastSync[0]);
            appendInt32(destData, m_matrixLfoLastSync[1]);

            // without a device (editor only) the state the session came with is kept
            std::vector<uint8_t> core;
            if(auto* dev = getMatrixDevice())
                dev->getState(core, synthLib::StateTypeGlobal);
            else
                core = m_matrixCoreState;
            if(!core.empty())
            {
                destData.append(core.data(), core.size());
                appendInt32(destData, static_cast<int32_t>(core.size()));
                appendInt32(destData, kMatrixCoreMagic);
            }
            appendInt32(destData, kMatrixLfoSyncMagic);
            appendInt32(destData, m_matrixLfoSync[0]);
            appendInt32(destData, m_matrixLfoSync[1]);
        }

        // ['DX7C':int32][4 words, see dx7Emu::Device::packFunctions]
        if(m_synthType == SynthType::DX7)
        {
            int32_t w[4];
            dx7Emu::Device::packFunctions(dx7Functions(), w);
            appendInt32(destData, kDx7CtrlMagic);
            for(const auto x : w)
                appendInt32(destData, x);
        }

        // Board the session was using, taken from the live device rather than the shared
        // value, so what is saved is what this instance actually booted.
        // ['E88D':int32][model:int32]
        if(m_synthType == SynthType::Emu88)
        {
            const int model = getEmu88Model();
            if(model >= 0)
            {
                appendInt32(destData, kEmu88BoardMagic);
                appendInt32(destData, static_cast<int32_t>(model));
            }
        }


#ifdef CUSTOM
        // [chain][length:int32]['FXCH':int32], after everything else. setStateInformation
        // cuts it off first, so the tail blocks above are still read from the end.
        std::vector<uint8_t> chain;
        m_fxChain->getState(chain);
        if(!chain.empty())
        {
            destData.append(chain.data(), chain.size());
            appendInt32(destData, static_cast<int32_t>(chain.size()));
            appendInt32(destData, kFxChainMagic);
        }
#endif
    }

    static bool readInt32(const uint8_t* bytes, int total, int& offset, int32_t& out)
    {
        if(offset + 4 > total) return false;
        std::memcpy(&out, bytes + offset, 4);
        offset += 4;
        return true;
    }

    static bool readString(const uint8_t* bytes, int total, int& offset, std::string& out)
    {
        int32_t len = 0;
        if(!readInt32(bytes, total, offset, len)) return false;
        if(len < 0 || offset + len > total) return false;
        out.assign(reinterpret_cast<const char*>(bytes + offset), static_cast<size_t>(len));
        offset += len;
        return true;
    }

    static bool readBytes(const uint8_t* bytes, int total, int& offset, std::vector<uint8_t>& out)
    {
        int32_t len = 0;
        if(!readInt32(bytes, total, offset, len)) return false;
        if(len < 0 || offset + len > total) return false;
        out.assign(bytes + offset, bytes + offset + len);
        offset += len;
        return true;
    }

    void HeadlessProcessor::setStateInformation(const void* data, int sizeInBytes)
    {
        if(sizeInBytes < 4)
            return;
#ifdef RETRO_MACROS
        const juce::ScopedLock stateLock(m_stateLock);
        // the plan built for the old session must not write into the new one
        if(m_macros && !m_rackChild)
            m_macros->beginStateLoad();
#endif
#ifdef RETRO_FREEZE
        dropFrozen();
#endif

        const auto* bytes = static_cast<const uint8_t*>(data);
        int offset = 0;

#ifdef CUSTOM
        // unreleased builds after 2.2.1 put the racks after the chain
        std::vector<uint8_t> racks;
        {
            int32_t magic = 0, length = 0;
            if(sizeInBytes >= 12)
            {
                std::memcpy(&magic, bytes + sizeInBytes - 4, 4);
                std::memcpy(&length, bytes + sizeInBytes - 8, 4);
            }
            if(magic == kRacksTailMagic && length > 0 && length <= sizeInBytes - 12)
            {
                sizeInBytes -= length + 8;
                racks.assign(bytes + sizeInBytes, bytes + sizeInBytes + length);
            }
        }
        {
            std::vector<uint8_t> chain;
            int32_t magic = 0, length = 0;
            if(sizeInBytes >= 12)
            {
                std::memcpy(&magic, bytes + sizeInBytes - 4, 4);
                std::memcpy(&length, bytes + sizeInBytes - 8, 4);
            }
            if(magic == kFxChainMagic && length > 0 && length <= sizeInBytes - 12)
            {
                sizeInBytes -= length + 8;
                chain.assign(bytes + sizeInBytes, bytes + sizeInBytes + length);
            }
            m_fxChain->setState(chain);
            refreshFxLatency();
        }
#endif

        int32_t synthTypeInt = 0;
        if(!readInt32(bytes, sizeInBytes, offset, synthTypeInt)) return;

        std::string romPath, sysexFilePath, patchName;
        std::vector<uint8_t> sysexData;

        readString(bytes, sizeInBytes, offset, romPath);
        readString(bytes, sizeInBytes, offset, sysexFilePath);
        readString(bytes, sizeInBytes, offset, patchName);
        readBytes (bytes, sizeInBytes, offset, sysexData);

        // currentProgram + editor size are appended after sysexData (optional, backwards compat).
        int32_t savedProgram = 0;
        readInt32(bytes, sizeInBytes, offset, savedProgram);

        int32_t editorW = 0, editorH = 0;
        readInt32(bytes, sizeInBytes, offset, editorW);
        readInt32(bytes, sizeInBytes, offset, editorH);
        if(editorW > 0 && editorH > 0)
        {
            m_savedEditorWidth  = static_cast<int>(editorW);
            m_savedEditorHeight = static_cast<int>(editorH);
            m_editorSizeDirty   = true;
        }

        const auto newType = static_cast<SynthType>(synthTypeInt);

        // The board sits in the last eight bytes, and it has to be known before the device
        // is created. Only the tail is examined: the blob also carries raw MIDI and sysex,
        // and scanning those for the tag could match one of their bytes. It goes to this
        // instance's own field, never SynthFactory's shared board, because an AU host
        // restores several instances at once and they would overwrite each other's.
        m_restoredEmu88Model = -1;
        if(newType == SynthType::Emu88 && sizeInBytes >= 8)
        {
            int32_t magic = 0, model = -1;
            std::memcpy(&magic, bytes + sizeInBytes - 8, 4);
            std::memcpy(&model, bytes + sizeInBytes - 4, 4);
            if(magic == kEmu88BoardMagic
               && model >= 0 && model < static_cast<int32_t>(emu88Lib::deviceModelCount()))
                m_restoredEmu88Model = model;
        }

        // Matrix LFO sync sits in the last twelve bytes, the core state before it; read before
        // boot so the device gets them
        m_matrixLfoSync[0] = m_matrixLfoSync[1] = 0;
        m_matrixLfoLastSync[0] = m_matrixLfoLastSync[1] = 0;
        std::vector<uint8_t> matrixCoreState;
        if(newType == SynthType::Matrix && sizeInBytes >= 12)
        {
            int32_t magic = 0, lfo1 = 0, lfo2 = 0;
            std::memcpy(&magic, bytes + sizeInBytes - 12, 4);
            std::memcpy(&lfo1, bytes + sizeInBytes - 8, 4);
            std::memcpy(&lfo2, bytes + sizeInBytes - 4, 4);
            const auto count = getMatrixLfoDivisionCount();
            if(magic == kMatrixLfoSyncMagic && lfo1 >= 0 && lfo1 < count && lfo2 >= 0 && lfo2 < count)
            {
                m_matrixLfoSync[0] = lfo1;
                m_matrixLfoSync[1] = lfo2;

                int32_t coreMagic = 0, coreLength = 0;
                if(sizeInBytes >= 20)
                {
                    std::memcpy(&coreMagic, bytes + sizeInBytes - 16, 4);
                    std::memcpy(&coreLength, bytes + sizeInBytes - 20, 4);
                }
                int lastEnd = sizeInBytes - 12;
                if(coreMagic == kMatrixCoreMagic && coreLength > 0 && coreLength <= sizeInBytes - 20)
                {
                    matrixCoreState.assign(bytes + sizeInBytes - 20 - coreLength, bytes + sizeInBytes - 20);
                    lastEnd = sizeInBytes - 20 - coreLength;
                }

                int32_t lastMagic = 0, last1 = 0, last2 = 0;
                if(lastEnd >= 12)
                {
                    std::memcpy(&lastMagic, bytes + lastEnd - 12, 4);
                    std::memcpy(&last1, bytes + lastEnd - 8, 4);
                    std::memcpy(&last2, bytes + lastEnd - 4, 4);
                }
                if(lastMagic == kMatrixLastSyncMagic && last1 >= 0 && last1 < count && last2 >= 0 && last2 < count)
                {
                    m_matrixLfoLastSync[0] = last1;
                    m_matrixLfoLastSync[1] = last2;
                }
            }
        }
        if(newType == SynthType::Matrix)
            m_matrixCoreState = matrixCoreState;

        // DX7 function settings sit in the last twenty bytes; sessions without them get the defaults
        m_dx7Fn = dx7Emu::Device::defaults();
        if(newType == SynthType::DX7 && sizeInBytes >= 20)
        {
            int32_t v[5] = {};
            std::memcpy(v, bytes + sizeInBytes - 20, 20);
            if(v[0] == kDx7CtrlMagic)
            {
                const int32_t w[4] = { v[1], v[2], v[3], v[4] };
                m_dx7Fn = dx7Emu::Device::unpackFunctions(w);
            }
        }

        m_corePanelHidden = false;

        // A patch fully describes these cores, so the one already running takes the session
        // without a reboot.
        const bool keepDevice = newType == m_synthType && romPath == m_romPath && !m_editorOnly
            && m_deviceError == synthLib::DeviceError::None && m_device
            && (newType == SynthType::Matrix || newType == SynthType::DX7 || newType == SynthType::OPL3
                || newType == SynthType::Ayumi || newType == SynthType::OpenB3 || newType == SynthType::CA72
                || newType == SynthType::OpenWurli || isHostedCore(newType));
        setSynthType(newType, romPath, keepDevice);
        if(newType == SynthType::Matrix)
            applyMatrixLfoSync();

        if(newType == SynthType::AkaiS1000)
        {
            // Akai: reload from the original file path.
            // ISO mode is determined below after reading extended state slots.
            // For now, just store the path — we reload after reading slots.
        }
        else if(newType == SynthType::SID)
        {
            // SID: bank lives in the .sng/.ins/.sid file (no embedded sysex).
            // Reload it and select the saved instrument.
            if(!sysexFilePath.empty() && juce::File(sysexFilePath).existsAsFile())
                loadPresetFromFile(sysexFilePath, patchName, static_cast<int>(savedProgram));
            else
                m_sysexFilePath = sysexFilePath; // path lost; keep for display
        }
        else if(newType == SynthType::Ayumi)
        {
            // Ayumi: reload the .ay preset by path (populates the folder/bank UI),
            // then the device state blob below restores live CC edits + engine.
            if(!sysexFilePath.empty() && juce::File(sysexFilePath).existsAsFile())
                loadPresetFromFile(sysexFilePath, patchName);
            else
                m_sysexFilePath = sysexFilePath; // path lost; keep for display
        }
        else if(newType == SynthType::OpenB3)
        {
            // OpenB3: reload the .fxp by path (folder/bank UI); the state blob below
            // then restores edits made since.
            if(!sysexFilePath.empty() && juce::File(sysexFilePath).existsAsFile())
                loadPresetFromFile(sysexFilePath, patchName);
            else
                m_sysexFilePath = sysexFilePath;
        }
#ifdef CUSTOM
        else if(isHostedCore(newType))
        {
            if(auto* dev = getHostedDevice(); dev && !sysexData.empty())
            {
                // a session of the N2X core holds its bank as sysex, Nordic 2 takes the same dumps
                if(newType == SynthType::NordN2X && sysexData[0] == 0xf0)
                    migrateN2xSession(*dev, sysexData, static_cast<int>(savedProgram), sysexFilePath);
                else
                    dev->setPluginState(sysexData);
            }
            pollHostedPreset();
        }
#endif
        else if(newType == SynthType::OPL3)
        {
            // OPL3: patch lives in the .sbi file (no embedded sysex). Reload it so
            // the instrument is recalled on project reopen.
            if(!sysexFilePath.empty() && juce::File(sysexFilePath).existsAsFile())
                loadPresetFromFile(sysexFilePath, patchName);
            else
                m_sysexFilePath = sysexFilePath; // path lost; keep for display
        }
        else
        {
            // loadPreset splits the bank, stores messages, and sends message[savedProgram].
            if(!sysexData.empty())
                loadPreset(sysexData, {}, patchName, static_cast<int>(savedProgram));

            // Restore the saved file path so navigatePatch can find the file in
            // the bank list for cross-bank navigation after a project reload.
            m_sysexFilePath = sysexFilePath;

            // Firmware-era Matrix session that played the internal memory: find the patch by
            // name in the folder banks (the old !ROM Bank files included), else start from Init
            if(newType == SynthType::Matrix && sysexData.empty() && matrixCoreState.empty())
            {
                const auto name = juce::String(patchName).trim();
                if(!restoreMatrixPatchByName(patchName, static_cast<int>(savedProgram)))
                {
                    m_patchName = "Init";
                    if(name.isNotEmpty() && name != "Init" && !readSettingsBool("matrixInternalMemoryNotice", false))
                        m_matrixMemoryNotice.store(true);
                }
            }
        }

        // After the bank message above was queued: the patch it sends still replaces the edit buffer.
        // A session without the block starts from init memory, not the previous project's
        if(newType == SynthType::Matrix)
            if(auto* dev = getMatrixDevice())
            {
                if(matrixCoreState.empty() || !dev->setState(matrixCoreState, synthLib::StateTypeGlobal))
                    dev->resetMemory();
            }

        // Restore OpenWurli device state blob (optional, backwards compatible)
        if(newType == SynthType::OpenWurli)
        {
            std::vector<uint8_t> owState;
            readBytes(bytes, sizeInBytes, offset, owState);
            if(!owState.empty())
                if(auto* ow = getOpenWurliDevice())
                    ow->setState(owState, synthLib::StateTypeGlobal);
        }

        // Restore Ayumi device state blob (engine + CC1..CC11 + name). Applied after
        // the .ay reload above so live CC edits win over the preset's stored values.
        if(newType == SynthType::Ayumi)
        {
            std::vector<uint8_t> ayState;
            readBytes(bytes, sizeInBytes, offset, ayState);
            if(!ayState.empty())
                if(auto* dev = getAyumiDevice())
                    dev->setState(ayState, synthLib::StateTypeGlobal);
        }

        if(newType == SynthType::OpenB3)
        {
            std::vector<uint8_t> b3State;
            readBytes(bytes, sizeInBytes, offset, b3State);
            if(!b3State.empty())
                if(auto* dev = getOpenB3Device())
                {
                    dev->setState(b3State, synthLib::StateTypeGlobal);
                    if(m_paramPool)
                        m_paramPool->syncFromCcValues(dev->getCcValues());
                }
        }

        if(newType == SynthType::CA72)
        {
            std::vector<uint8_t> caState;
            readBytes(bytes, sizeInBytes, offset, caState);
#ifdef CUSTOM
            // a session of the CA-72 core: MiniD takes the same parameters
            if(!caState.empty())
                if(auto* hosted = getHostedDevice(); hosted && miniDHosted)
                {
                    migrateCa72Session(*hosted, caState, sysexFilePath);
                    pollHostedPreset();
                }
#endif
        }

        // Restore Akai browse folder path (optional, backwards compatible)
        std::string browseFolder;
        if(readString(bytes, sizeInBytes, offset, browseFolder))
            m_akaiBrowseFolder = browseFolder;

        // Restore Akai extended state block (optional, backwards compatible)
        int32_t slotCount = 0;
        if(readInt32(bytes, sizeInBytes, offset, slotCount) && slotCount > 0)
        {
            int32_t slots[16] = {};
            const int toRead = std::min(static_cast<int>(slotCount), 16);
            for(int i = 0; i < toRead; ++i)
                readInt32(bytes, sizeInBytes, offset, slots[i]);
            // Skip any extra slots from a newer version
            for(int i = toRead; i < static_cast<int>(slotCount); ++i)
            {
                int32_t dummy = 0;
                readInt32(bytes, sizeInBytes, offset, dummy);
            }
            m_akaiSliceCount = static_cast<int>(slots[0]);
            m_akaiTuneCents  = static_cast<int>(slots[1]);
            m_akaiIsoMode    = (slots[2] != 0);
            // slots[3..15] reserved for future use
        }

        // Reload Akai content now that all state (including ISO flag) has been read
        if(newType == SynthType::AkaiS1000 && !sysexFilePath.empty())
        {
            if(m_akaiIsoMode)
            {
                // Reload from ISO
                loadAkaiIso(sysexFilePath);
                if(savedProgram > 0)
                    selectAkaiIsoPreset(static_cast<int>(savedProgram));
            }
            else
            {
                loadSoundFile(sysexFilePath);
                if(savedProgram > 0)
                    selectSoundPreset(static_cast<int>(savedProgram));
            }

            auto* dev = getAkaiDevice();
            if(dev)
            {
                if(m_akaiSliceCount > 0 && !m_akaiIsoMode)
                    dev->autoSlice(m_akaiSliceCount);
                if(m_akaiTuneCents != 0)
                    dev->setTuneCents(m_akaiTuneCents);
            }
        }

        // Restore host parameter slot edits (optional, appended after the Akai block).
        // Read the header unconditionally so offset stays usable for the blocks after it.
        // Applied at the end, once the session's slot links are in place.
        std::vector<std::pair<uint8_t, uint8_t>> restoredSlots;
        int32_t magic = 0, count = 0;
        const int paramsStart = offset;
        if(readInt32(bytes, sizeInBytes, offset, magic) && magic == 0x534d5250
           && readInt32(bytes, sizeInBytes, offset, count) && count >= 0
           && offset + count * 2 <= sizeInBytes)
        {
            if(m_paramPool && count > 0)
            {
                restoredSlots.reserve(static_cast<size_t>(count));
                for(int32_t i = 0; i < count; ++i)
                    restoredSlots.emplace_back(bytes[offset + i * 2], bytes[offset + i * 2 + 1]);
            }
            offset += count * 2;
        }
        else
        {
            // Not a params block (older state): rewind so the next block still parses.
            offset = paramsStart;
        }

        // Restore the 88emu per-part programs and the edited part (optional).
        int restorePart = -1;
        const int partsStart = offset;
        int32_t partsMagic = 0, partsCount = 0;
        if(newType == SynthType::Emu88
           && readInt32(bytes, sizeInBytes, offset, partsMagic) && partsMagic == kEmu88PartsMagic
           && readInt32(bytes, sizeInBytes, offset, partsCount) && partsCount > 0)
        {
            const int toRead = std::min(static_cast<int>(partsCount),
                                        static_cast<int>(m_emu88PartPrograms.size()));
            for(int i = 0; i < toRead; ++i)
            {
                int32_t prog = 0;
                readInt32(bytes, sizeInBytes, offset, prog);
                m_emu88PartPrograms[static_cast<size_t>(i)] = static_cast<int>(prog);
            }
            for(int i = toRead; i < static_cast<int>(partsCount); ++i)
            {
                int32_t dummy = 0;
                readInt32(bytes, sizeInBytes, offset, dummy);
            }

            int32_t savedPart = 0;
            if(readInt32(bytes, sizeInBytes, offset, savedPart) && savedPart >= 0 && savedPart < 16)
                restorePart = static_cast<int>(savedPart);
        }
        else
        {
            offset = partsStart;
        }

        // Restore the per-part variation banks (optional: absent in older sessions).
        // Read before the parts are restored, as that is what resends them to the board.
        const int banksStart = offset;
        int32_t banksMagic = 0, banksCount = 0;
        if(newType == SynthType::Emu88
           && readInt32(bytes, sizeInBytes, offset, banksMagic) && banksMagic == kEmu88BanksMagic
           && readInt32(bytes, sizeInBytes, offset, banksCount) && banksCount > 0)
        {
            const auto readBanks = [&](std::array<int, 16>& dst)
            {
                const int toRead = std::min(static_cast<int>(banksCount), static_cast<int>(dst.size()));
                for(int i = 0; i < toRead; ++i)
                {
                    int32_t v = 0;
                    readInt32(bytes, sizeInBytes, offset, v);
                    dst[static_cast<size_t>(i)] = juce::jlimit(0, 127, static_cast<int>(v));
                }
                for(int i = toRead; i < static_cast<int>(banksCount); ++i)
                {
                    int32_t dummy = 0;
                    readInt32(bytes, sizeInBytes, offset, dummy);
                }
            };
            readBanks(m_emu88PartBankMsb);
            readBanks(m_emu88PartBankLsb);
        }
        else
        {
            offset = banksStart;
        }

        // Restore the per-part rhythm assignment (optional). Also read before the parts
        // are restored: it decides whether a part's program is a kit or a tone.
        const int rhythmStart = offset;
        int32_t rhythmMagic = 0, rhythmCount = 0;
        if(newType == SynthType::Emu88
           && readInt32(bytes, sizeInBytes, offset, rhythmMagic) && rhythmMagic == kEmu88RhythmMagic
           && readInt32(bytes, sizeInBytes, offset, rhythmCount) && rhythmCount > 0)
        {
            const int toRead = std::min(static_cast<int>(rhythmCount),
                                        static_cast<int>(m_emu88PartRhythm.size()));
            for(int i = 0; i < toRead; ++i)
            {
                int32_t v = 0;
                readInt32(bytes, sizeInBytes, offset, v);
                m_emu88PartRhythm[static_cast<size_t>(i)] = juce::jlimit(0, 127, static_cast<int>(v));
            }
            for(int i = toRead; i < static_cast<int>(rhythmCount); ++i)
            {
                int32_t dummy = 0;
                readInt32(bytes, sizeInBytes, offset, dummy);
            }
        }
        else
        {
            offset = rhythmStart;
        }

        if(restorePart >= 0)
            restoreEmu88Parts(restorePart);

        // Restore the loaded MIDI song (optional).
        const int midiStart = offset;
        int32_t midiMagic = 0;
        std::string midiName;
        std::vector<uint8_t> midiData;
        if(newType == SynthType::Emu88
           && readInt32(bytes, sizeInBytes, offset, midiMagic) && midiMagic == kEmu88MidiMagic
           && readString(bytes, sizeInBytes, offset, midiName)
           && readBytes(bytes, sizeInBytes, offset, midiData)
           && !midiData.empty())
        {
            loadMidiFile(std::move(midiData), midiName);
        }
        else
        {
            offset = midiStart;
        }

        // Restore the MIDI playlist (optional). Paths only: the song above plays even if
        // they are gone. Older sessions have no block and keep the global options.
        if(newType == SynthType::Emu88)
        {
            const int playlistStart = offset;
            int32_t playlistMagic = 0, options = 0, playlistIndex = 0, playlistCount = 0;
            std::vector<std::string> playlist;
            bool playlistOk = readInt32(bytes, sizeInBytes, offset, playlistMagic)
                           && playlistMagic == kEmu88PlaylistMagic
                           && readInt32(bytes, sizeInBytes, offset, options)
                           && readInt32(bytes, sizeInBytes, offset, playlistIndex)
                           && readInt32(bytes, sizeInBytes, offset, playlistCount)
                           && playlistCount >= 0;
            for(int32_t i = 0; playlistOk && i < playlistCount; ++i)
            {
                std::string path;
                playlistOk = readString(bytes, sizeInBytes, offset, path);
                playlist.push_back(std::move(path));
            }
            if(playlistOk)
            {
                m_midiStopAtEnd = (options & 1) != 0;
                m_midiShuffle   = (options & 2) != 0;
            }
            else
            {
                offset = playlistStart;
                playlist.clear();
                playlistIndex = 0;
            }
            setMidiPlaylist(std::move(playlist), playlistIndex);
        }

        // Restore the Trackermeister module (optional).
        if(newType == SynthType::Trackermeister)
        {
            const int trackerStart = offset;
            int32_t trackerMagic = 0, sync = 0;
            std::string name;
            std::vector<uint8_t> data;
            if(readInt32(bytes, sizeInBytes, offset, trackerMagic) && trackerMagic == kTrackerMagic
               && readString(bytes, sizeInBytes, offset, name)
               && readInt32(bytes, sizeInBytes, offset, sync)
               && readBytes(bytes, sizeInBytes, offset, data))
            {
                m_trackerTempoSync = sync != 0;
                m_trackerFileName  = name;
                m_trackerFileData  = std::move(data);
            }
            else
            {
                offset = trackerStart;
                m_trackerFileName.clear();
                m_trackerFileData.clear();
            }

            // The playlist is paths only: the loaded module above plays even if they are gone.
            const int playlistStart = offset;
            int32_t playlistMagic = 0, playlistIndex = 0, playlistCount = 0;
            std::vector<std::string> playlist;
            bool playlistOk = readInt32(bytes, sizeInBytes, offset, playlistMagic)
                           && playlistMagic == kTrackerPlaylistMagic
                           && readInt32(bytes, sizeInBytes, offset, playlistIndex)
                           && readInt32(bytes, sizeInBytes, offset, playlistCount)
                           && playlistCount >= 0;
            for(int32_t i = 0; playlistOk && i < playlistCount; ++i)
            {
                std::string path;
                playlistOk = readString(bytes, sizeInBytes, offset, path);
                playlist.push_back(std::move(path));
            }
            if(!playlistOk)
            {
                offset = playlistStart;
                playlist.clear();
                playlistIndex = 0;
            }
            // Older sessions have no options block and keep the global default.
            const int optionsStart = offset;
            int32_t optionsMagic = 0, options = 0;
            if(readInt32(bytes, sizeInBytes, offset, optionsMagic) && optionsMagic == kTrackerOptionsMagic
               && readInt32(bytes, sizeInBytes, offset, options))
            {
                m_trackerStopAtEnd = (options & 1) != 0;
                m_trackerShuffle   = (options & 2) != 0;
                m_trackerWaitPatternEnd = (options & 4) == 0;
            }
            else
                offset = optionsStart;

            setTrackerPlaylist(std::move(playlist), playlistIndex);

            if(auto* dev = getTrackerDevice())
                dev->unloadModule();
            reloadTrackerModule();
        }

#ifdef CUSTOM
        // optional slot links block; sessions without one keep the settings.xml links
        {
            const int linksStart = offset;
            int32_t linksMagic = 0;
            std::string links;
            if(readInt32(bytes, sizeInBytes, offset, linksMagic) && linksMagic == kSlotLinksMagic
               && readString(bytes, sizeInBytes, offset, links))
            {
                const bool nordic2 = nordic2Hosted && m_synthType == SynthType::NordN2X;
                if(nordic2)
                {
                    m_nordic2Links = links;
                    if(auto* dev = getHostedDevice(); dev && m_paramPool)
                        m_paramPool->bindHosted(&dev->getPlugin(), SynthType::NordN2X, links);
                }
                else if(m_board && m_paramPool && m_board->map())
                {
                    // relinking rebinds every slot to its default, so the patch is read again
                    board::applySlotLinkRecords(m_synthType, *m_board, *m_paramPool, links);
                    syncParamsToProgram(m_currentProgram);
                    if(isHostedCore(m_synthType))
                        if(auto* dev = getHostedDevice())
                            m_paramPool->bindHosted(&dev->getPlugin());
                }

                const int editsStart = offset;
                int32_t editsMagic = 0;
                std::string edits;
                if(readInt32(bytes, sizeInBytes, offset, editsMagic) && editsMagic == kBoardEditsMagic
                   && readString(bytes, sizeInBytes, offset, edits))
                {
                    // off the message thread, after the queued clear from loadPreset
                    if(nordic2)
                        applyN2xBoardEdits(edits);
                    else if(juce::MessageManager::existsAndIsCurrentThread())
                        m_board->restoreEditRecords(edits);
                    else
                        juce::MessageManager::callAsync([this, edits] { m_board->restoreEditRecords(edits); });
                }
                else
                    offset = editsStart;
            }
            else
                offset = linksStart;
        }

        {
            const int racksStart = offset;
            int32_t racksMagic = 0, racksLength = 0;
            if(readInt32(bytes, sizeInBytes, offset, racksMagic) && racksMagic == kRacksMagic
               && readInt32(bytes, sizeInBytes, offset, racksLength) && racksLength > 0
               && racksLength <= sizeInBytes - offset)
            {
                racks.assign(bytes + offset, bytes + offset + racksLength);
                offset += racksLength;
            }
            else
                offset = racksStart;
        }
        if(!m_rackChild)
            restoreRacks(std::move(racks));
#ifdef RETRO_FREEZE
        if(!m_rackChild)
        {
            const int frozenStart = offset;
            int32_t frozenMagic = 0, delayUs = 0;
            std::string frozenPath;
            if(readInt32(bytes, sizeInBytes, offset, frozenMagic) && frozenMagic == kFrozenMagic
               && readString(bytes, sizeInBytes, offset, frozenPath) && readInt32(bytes, sizeInBytes, offset, delayUs))
            {
                const juce::File zbp{juce::String(frozenPath)};
                if(!frozenPath.empty() && zbp.existsAsFile())
                    installFrozen(zbp, std::max(0, delayUs) / 1.0e6);
            }
            else
                offset = frozenStart;
        }
#endif
#ifdef RETRO_MACROS
        // a state without the block (older sessions and rack stacks) leaves the macros as they are
        {
            const int macrosStart = offset;
            int32_t macrosMagic = 0;
            std::vector<uint8_t> macros;
            if(readInt32(bytes, sizeInBytes, offset, macrosMagic) && macrosMagic == kMacrosMagic
               && readBytes(bytes, sizeInBytes, offset, macros))
            {
                if(m_macros && !m_rackChild)
                    m_macros->setState(macros);
            }
            else
                offset = macrosStart;
        }
#endif
#endif

        if(m_paramPool && !restoredSlots.empty())
            m_paramPool->restoreValues(restoredSlots);
#ifdef RETRO_MACROS
        // a bounce right after the load starts with the plan in place
        if(m_macros && !m_rackChild && juce::MessageManager::existsAndIsCurrentThread())
            m_macros->refresh();
#endif
    }
}
