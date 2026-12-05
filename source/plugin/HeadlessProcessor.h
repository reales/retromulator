#pragma once

#include "SynthType.h"
#include "PlaylistOrder.h"
#include "StandaloneTransport.h"
#include "jucePluginLib/processor.h"
#include "synthLib/midiTypes.h"
#include "dx7Lib/clean/Global.h"
#ifndef CUSTOM
#  include "synthLib/deviceTypes.h"
#endif

#include <algorithm>
#include <array>
#include <vector>
#include <string>
#include <cstdint>
#include <atomic>
#include <memory>
#include <thread>
#include <functional>
#include <mutex>

namespace akaiLib { class Device; }
namespace openWurliLib { class Device; }
namespace opl3Lib { class Device; }
namespace sidLib { class Device; }
namespace ayumiLib { class Device; }
namespace openB3Lib { class Device; }
namespace emu88Lib { class HardwareDevice; }
namespace trackerLib { class Device; }
namespace matrixLib { class Device; }
#ifdef RETRO_FREEZE
#  include "../custom/freeze/FreezeTypes.h"
namespace retromulator::freeze { class Player; }
#endif
#ifdef CUSTOM
namespace retromulator::board { class MidiInParser; class Board; }
namespace retromulator::hosted { class Device; }
namespace retromulator::fx { class Chain; }
namespace retromulator::rack { class RackHost; struct RackMix; }
#endif
#ifdef RETRO_MACROS
namespace retromulator::macro { class Engine; }
#endif

namespace retromulator
{
    class ParameterPool;

    class HeadlessProcessor final : public pluginLib::Processor
    {
    public:
        // withMacros: false for child racks and freeze clones, which use the owner's macros
        explicit HeadlessProcessor(bool withMacros = true);
        ~HeadlessProcessor() override;


        // ── Synth hot-swap ──────────────────────────────────────────────────
        // keepDevice resets the core's state but leaves its running sound engine in place.
        void setSynthType(SynthType type, const std::string& romPath = {}, bool keepDevice = false);
        // Async version: boots the device on a background thread, then calls
        // onComplete on the message thread. GUI stays responsive during boot.
        static int latencyBlocksFor(SynthType type);

        // MIDI out: pass the core's own output to the host. Saved in settings.xml.
        bool isMidiOutCore() const { return m_midiOutCore; }
        void setMidiOutCore(bool enabled, bool save = true);

        // OpenWurli's program combo edits the engine directly: copy its values to the slots.
        void syncOpenWurliSlots();
        void setSynthTypeAsync(SynthType type, const std::string& romPath,
                               std::function<void()> onComplete);
        // Editor only: the core's board and parameters with no sound engine, for editing the
        // real synth over MIDI out. Saved per core in settings.xml; the setSynthType calls
        // select a saved core this way.
        void setSynthTypeEditorOnly(SynthType type);
        bool isEditorOnly() const { return m_editorOnly.load(); }
        static bool isEditorOnlySaved(SynthType type);
        static void setEditorOnlySaved(SynthType type, bool enabled);
        // A flag in settings.xml, shared by every instance.
        static bool readSettingFlag(const char* name, bool fallback);
        static void writeSettingFlag(const char* name, bool value);

        // Standalone only: 56k cores need a 512 sample buffer minimum, others use the device default.
        void applyStandaloneBufferSize();
        SynthType getSynthType() const { return m_synthType; }

        // ── Preset loading ──────────────────────────────────────────────────
        // Load raw SysEx data. Splits into individual messages, sends message[programIndex].
        // Copies the file to the data folder if a path is provided.
        bool loadPreset(const std::vector<uint8_t>& sysexData,
                        const std::string& sourcePath = {},
                        const std::string& patchName  = {},
                        int programIndex = 0);

        // Load SysEx from a file path. Auto-copies to data folder.
        bool loadPresetFromFile(const std::string& filePath,
                                const std::string& patchName = {},
                                int programIndex = 0);

        // Select a program within the currently loaded bank (0-based).
        // Returns false if index is out of range.
        bool selectProgram(int index);

        // ── Preset export ───────────────────────────────────────────────────
        // Export the current program as a single-patch .syx file.
        // The patch name (from m_programNames or m_patchName) is embedded using
        // the Aura editor name extension (10 ASCII bytes before F7).
        // Returns true on success.
        bool exportCurrentPresetToFile(const std::string& destPath) const;

        // Export the entire loaded bank as a .syx file.
        // Names for all programs are embedded in each message.
        bool exportCurrentBankToFile(const std::string& destPath) const;

        // Export the loaded Virus bank converted to a different model version.
        // targetVersion: 'A', 'B', or 'C'.  Remaps C-only parameters (analog
        // filters, saturation) to safe equivalents for the older model.
        // Returns the number of patches converted, or -1 on error.
        int exportConvertedVirusBank(const std::string& destPath, char targetVersion) const;

        // ── Sound file loading (Akai S1000) ──────────────────────────────────
        // Load a sound file (SFZ/SF2/WAV/FLAC/ZBP/ZBB) into the Akai device.
        // Returns true on success. Populates program names from SF2/ZBP presets.
        bool loadSoundFile(const std::string& filePath);

        // Load an Akai ISO/BIN/CUE disk image. Scans partitions and populates
        // program names with "A: ProgramName" labels. Returns true on success.
        bool loadAkaiIso(const std::string& filePath);

        // Select a program from the loaded Akai ISO.
        bool selectAkaiIsoPreset(int index);

        // Select a preset within a multi-preset sound file (SF2/ZBP).
        bool selectSoundPreset(int index);

        // Returns the Akai device if the current synth type is AkaiS1000, else nullptr.
        akaiLib::Device* getAkaiDevice() const;

        // Returns the OpenWurli device if the current synth type is OpenWurli, else nullptr.
        openWurliLib::Device* getOpenWurliDevice() const;

        // Returns the OPL3 device if the current synth type is OPL3, else nullptr.
        opl3Lib::Device* getOpl3Device() const;

        // Returns the SID device if the current synth type is SID, else nullptr.
        sidLib::Device* getSidDevice() const;

        // Returns the Ayumi device if the current synth type is Ayumi, else nullptr.
        ayumiLib::Device* getAyumiDevice() const;

        // Returns the OpenB3 device if the current synth type is OpenB3, else nullptr.
        openB3Lib::Device* getOpenB3Device() const;



#ifdef CUSTOM
        // The plugin hosted as the OPL core, or nullptr if another core is loaded.
        hosted::Device* getHostedDevice() const;

        // Message thread. Loads one of the hosted plugin's presets (bank = folder).
        bool selectHostedPreset(int bank, int preset);
        void migrateN2xSession(hosted::Device& _dev, const std::vector<uint8_t>& _sysex, int _program, const std::string& _file);
        void migrateCa72Session(hosted::Device& _dev, const std::vector<uint8_t>& _state, const std::string& _file);
        void applyN2xBoardEdits(const std::string& _edits);
        std::string m_nordic2Links;   // the slot relinks of a session from the N2X core
        std::vector<uint8_t> m_nordic2Dump;   // that session's dump, until its board edits are in it
        // Message thread. Takes the name of what the plugin has loaded, also from its own editor.
        void pollHostedPreset();
        int getHostedBank() const { return m_hostedBank; }
        // Message thread. Reads the plugin's folders again and rebuilds the program list.
        void rescanHostedPresets();

        // The None core's VST3 effect chain, run on the audio input.
        fx::Chain& getFxChain() const { return *m_fxChain; }
        // Message thread. Reports the chain's latency on top of the core's when it changed.
        void refreshFxLatency();

        // Extra racks: child processors mixed into this one. Children have no racks of their own.
        rack::RackHost& getRackHost() const { return *m_rackHost; }
        bool isRackChild() const { return m_rackChild; }
        void setRackChild(bool child) { m_rackChild = child; }
        // The processor at the top of the stack: this one unless it is a child rack.
        HeadlessProcessor& getRackOwner() { return m_rackOwner ? *m_rackOwner : *this; }
        void setRackOwner(HeadlessProcessor* owner) { m_rackOwner = owner; }
#ifdef RETRO_MACROS
        // The stack's macros, owned by the top processor.
        macro::Engine& getMacros() { return *getRackOwner().m_macros; }
        macro::Engine* findMacros() { return getRackOwner().m_macros.get(); }
        bool isFrozenNow() const;
        // Owner audio thread: a macro's MIDI for this rack, played at the start of its next block.
        // Lock-free; false when full.
        bool pushMacroMidi(const uint8_t* data, size_t size, SynthType core);
        // Hosted sends from the owner's audio thread hold it, so a core switch can't free the plugin under them.
        juce::CriticalSection& getCoreLock() { return m_coreLock; }
        // A core switch or reboot tears the core down outside the lock, with this raised.
        bool isCoreSuspended() const { return m_coreSuspended.load(std::memory_order_acquire) != 0; }
        // Unique per processor for the plugin's lifetime: a new rack at a freed rack's address differs.
        uint64_t getMacroSerial() const { return m_macroSerial; }
        // Held through setStateInformation, so the macros' poll skips a tick while a host thread loads.
        juce::CriticalSection& getStateLock() { return m_stateLock; }
#endif
        // Core latency without this processor's fx chain: rack 0's share for alignment.
        int getCoreLatencySamples() const { return m_coreLatencySamples.load(std::memory_order_relaxed); }
        // Message thread. Re-reports latency after racks or a child's latency changed.
        void updateRackLatency();
#endif

        // 88emu (SC-88 family) device, or nullptr if another core is loaded.
        emu88Lib::HardwareDevice* getEmu88Device() const;
        // Board currently booted, as emu88Lib::DeviceModel, or -1.
        int getEmu88Model() const;

        // The 88emu part the editor edits, 0-15 (part 10 of the panel is index 9, the
        // drum part). Parameters and program changes address this part; the device stays
        // multitimbral on all 16 channels regardless.
        int  getEmu88Part() const;
        void setEmu88Part(int part);
        // Replay every part's saved program onto the freshly booted board and select
        // the part that was being edited. Used when restoring plugin state.
        void restoreEmu88Parts(int part);
        // Put every part back on program 0, matching a GS/GM reset.
        void resetEmu88Parts();
        // Send each part's cached program to the board on its own channel.
        void sendEmu88PartPrograms();
        // Set one part's program and send it to the board. Used by the per-part program
        // parameters, so automating a part does not depend on the Part selector.
        void setEmu88PartProgram(int part, int program);
        // Track a program change the board already received (MIDI file, external gear):
        // updates the cached view only, never echoes back to the device.
        void onEmu88ProgramChange(int part, int program);
        // CC0 / CC32 on a part, so a restore can put the variation back, not just the tone.
        void onEmu88BankSelect(int part, int cc, int value);
        // Select a variation bank on a part and send it, followed by the part's program:
        // a bank select only takes effect on the next program change.
        void setEmu88PartBank(int part, int cc, int value);
        // Cached CC0 (cc 0) or CC32 (cc 32) of a part.
        int getEmu88PartBank(int part, int cc) const;
        // True while the part is a drum part: part 10 by default, or any part a GS
        // "Use For Rhythm Part" message has switched over.
        bool isEmu88PartRhythm(int part) const;
        // Switch a part between melodic and drums, sending the GS message that does it.
        // value: 0 melodic, 1-2 a drum map.
        void setEmu88PartRhythm(int part, int value);
        // Track a GS sysex the board already received. Only the messages that move state
        // the plugin caches are read; everything else passes through untouched.
        void onEmu88Sysex(const std::vector<uint8_t>& data);
        // Name of a program on a part, from the loaded ROM: kits for part 10, tones
        // otherwise. Empty if the ROM set is missing or the index has no entry.
        std::string getEmu88ProgramName(int part, int program) const;
        // Queue a raw SysEx message for the device.
        void sendSysex(const std::vector<uint8_t>& data);

        // Play a short built-in multitimbral phrase so the loaded board can be auditioned
        // without external MIDI. Sequenced on the audio thread with sample offsets.
        void triggerDemoSequence();

        // ── MIDI file playback ──────────────────────────────────────────────
        // Transport notes, matching the on-screen keyboard's octave numbering where
        // middle C (60) is C4, so these are C1 and D1.
        static constexpr int kMidiPlayNote = 24;
        static constexpr int kMidiStopNote = 26;
        static constexpr int kMidiPrevNote = 25;   // C#1, playlist
        static constexpr int kMidiNextNote = 27;   // D#1, playlist

        // Parse and keep a MIDI file. The bytes are held so the song survives in the
        // plugin state; .mid files are small enough to travel with the session.
        bool loadMidiFile(std::vector<uint8_t>&& data, const std::string& fileName);
        bool hasMidiFile() const { return !m_midiSongEvents.empty(); }
        std::string getMidiFileName() const { return m_midiFileName; }
        // Imported songs are copied into the 88emu data folder and listed here, newest
        // first. Copies, not the original paths: an iOS pick is security-scoped and may
        // not be reachable on the next launch.
        static std::vector<std::string> getRecentMidiFiles();
        static void addRecentMidiFile(const std::string& fileName);
        bool loadRecentMidiFile(const std::string& fileName);

        // Playlist: full paths, kept in the plugin state. More than one entry is playlist
        // mode: a song that ends starts the next one, and C#1 and D#1 step through it.
        // Folders are scanned for .mid files and .m3u/.m3u8 files are expanded. append
        // adds after the current entries and keeps the song loaded. Nothing starts playing.
        bool openMidiPaths(const std::vector<std::string>& paths, bool append = false);
        void clearMidiPlaylist();
        const std::vector<std::string>& getMidiPlaylist() const { return m_midiPlaylist; }
        int  getMidiPlaylistIndex() const { return m_midiPlaylistIndex; }
        bool isMidiPlaylistMode() const { return m_midiPlaylist.size() > 1; }
        // Loads that entry and plays it. Entries that do not load are skipped forward.
        bool playMidiPlaylistIndex(int index);
        bool stepMidiPlaylist(int delta);
        bool exportMidiPlaylist(const juce::File& m3uFile) const;
        // Same meaning and storage as the tracker's options, kept apart from them.
        bool getMidiShuffle() const { return m_midiShuffle; }
        void setMidiShuffle(bool enabled);
        bool getMidiStopAtEnd() const { return m_midiStopAtEnd; }
        void setMidiStopAtEnd(bool enabled);

        // ── Offline render ──────────────────────────────────────────────────
        // Renders the loaded song on a background thread, 48 kHz stereo: WAV at 24 bit
        // or MP3 at 320 kbps. Live audio is suspended for the duration: there is one
        // board, and it cannot be at two transport positions at once.
        // destUrl is what the save dialog returned. The render writes to a file the app
        // owns and copies out at the end: a chosen iOS location is security-scoped and
        // cannot be written to directly.
        enum class RenderFormat : uint8_t { Wav, Mp3 };
        bool startMidiRender(const juce::URL& destUrl, RenderFormat format);
        // Every playlist entry into that folder, named "01 song.wav" in playlist order.
        bool startMidiPlaylistRender(const juce::File& folder, RenderFormat format);
        void cancelMidiRender();
        bool isMidiRendering() const { return m_renderActive.load(); }
        // 0..1, for the editor's progress display.
        float getMidiRenderProgress() const { return m_renderProgress.load(); }
#ifdef RETRO_FREEZE
        // ── Freeze ──────────────────────────────────────────────────────────
        // Samples rack 0, its child racks and the master fx chain into a .zbp the Akai core then plays.
        bool  startFreeze(int quality, bool replace = false);   // freeze::Quality as int; false: busy, unregistered, None core, rack child, not prepared
        // The .zbp a freeze at this quality writes by default (named after the preset). replace overwrites it.
        juce::File freezeFile(int quality) const;
        void  cancelFreeze();
        bool  isFreezing() const { return m_freezeBusy.load(); }
        float getFreezeProgress() const { return m_freezeProgress.load(); }
        // Message thread, after isFreezing() went false: returns once. Empty = nothing/cancelled, else "ok:<path>" or "error:<message>"
        juce::String takeFreezeResult();
        // Frozen: the .zbp plays in place of core, racks and fx, which stay loaded but idle.
        bool  canUnfreeze() const;        // this processor is frozen
        juce::File getFrozenFile();       // the .zbp it plays, empty when not frozen
        bool  unfreeze();                 // message thread
#endif

        // Both are safe from any thread; the audio thread picks the request up.
        void playMidiFile();
        void stopMidiFile();
        bool isMidiFilePlaying() const { return m_midiPlayState.load() != MidiPlayState::Stopped; }
        // 0..1 activity for one channel, for the editor's meter. The audio thread owns
        // the decay, so reading this is free and the fall rate is independent of how
        // often the editor repaints.
        float getMidiChannelLevel(int channel) const;
        // 16 MIDI channels, or one bar per module channel for the tracker (1..16).
        int getMidiMeterBars() const;

        // Message thread, periodic: mirrors the edited part and program into their
        // host parameters so automation lanes show the real state.
        void pollEmu88Params();

        // Ayumi chip variant: 0 = YM2149, 1 = AY-3-8910. No-op if not Ayumi.
        int  getAyumiEngine() const;
        void setAyumiEngine(int isAY);

        // Push the sorted .ay file list of the given folder to the Ayumi device
        // so MIDI Program Change 0..N selects file 1..N+1. No-op if not Ayumi.
        void updateAyumiProgramList(const std::string& bankFolder);

        // Poll a latched MIDI Program Change from the Ayumi device and load the
        // corresponding .ay file on the message thread. Call periodically from the
        // editor timer. No-op if not Ayumi or nothing pending.
        void pollAyumiProgramChange();

        // OpenB3 and CA-72 counterparts: .fxp files of the active bank answer MIDI Program Change.
        void updateFxpProgramList(const std::string& bankFolder);
        void pollFxpProgramChange();

        // Message thread. Writes the current OpenB3 / CA-72 settings to <data>/<core>/User/<name>.fxp
        // and loads it, so it shows in the preset list. Returns the file, empty on failure.
        std::string saveFxpPreset(const std::string& name);

        // ── Program bank accessors ──────────────────────────────────────────
        // m_bankStride: number of raw sysex messages per logical program (1 for most
        // synths; >1 for JE-8086 where each performance = several sub-messages).
        int getProgramCount()   const
        {
            // SID has no sysex bank; instrument count lives in m_programNames.
            if(m_bankMessages.empty() && !m_programNames.empty())
                return static_cast<int>(m_programNames.size());
            return static_cast<int>(m_bankMessages.size()) / m_bankStride;
        }
        int getCurrentProgram() override { return m_currentProgram; }
        int getNumPrograms() override { return std::max(1, getProgramCount()); }
        void setCurrentProgram(int index) override
        {
            if(index != m_currentProgram)
                selectProgram(index);
        }
        const juce::String getProgramName(int index) override
        {
            if(index >= 0 && index < static_cast<int>(m_programNames.size()))
                return m_programNames[static_cast<size_t>(index)];
            return index >= 0 && index < getProgramCount() ? juce::String("Program ") + juce::String(index + 1) : juce::String();
        }

        // 128 fixed host parameters, rebound per core. Null until the constructor finishes.
        ParameterPool* getParameterPool() const { return m_paramPool.get(); }
#ifdef CUSTOM
        // NRPN / 14-bit CC to the core's own messages. Null until the constructor finishes.
        board::MidiInParser* getMidiInParser() const { return m_midiInParser.get(); }
        // Every parameter of the current core's map, for the board view. Message thread.
        board::Board* getBoard() const { return m_board.get(); }
#endif

        // ── Data folder helpers ─────────────────────────────────────────────
        static std::string getDataFolder();

        // Creates a data subfolder. A 0-byte plain file at that path (left by a zip
        // directory entry written as a file) is removed first, since it blocks the folder.
        static bool ensureDataDirectory(const juce::File& dir);
        static std::string getSynthDataFolder(SynthType type);
        static std::string getLastLoadFolder(SynthType type);
        static void        setLastLoadFolder(SynthType type, const std::string& folder);

        // ── pluginLib::Processor pure virtuals ──────────────────────────────
        synthLib::Device* createDevice() override;
        pluginLib::Controller* createController() override;

        // ── State accessors for editor ──────────────────────────────────────
        const std::string& getRomPath()       const { return m_romPath; }
        const std::string& getSysexFilePath() const { return m_sysexFilePath; }
        const std::string& getPatchName()     const { return m_patchName; }
#ifndef CUSTOM
        // Raw device error — available in GPL builds only.
        // Use isFirmwareMissing() / hasDeviceError() from proprietary code.
        synthLib::DeviceError getDeviceError() const { return m_deviceError; }
#endif
        bool isFirmwareMissing() const;
        bool hasDeviceError() const;

        // Returns true if a valid ROM can be found for the given synth type.
        // Wraps each synth-specific ROM loader — keeps GPL headers out of the editor.
        static bool isRomValid(SynthType type);

        // Fill m_programNames with the booted board's capital tones read from its ROM.
        void loadEmu88ToneNames();

        // Registers an additional directory for all ROM loaders to search.
        static void addRomSearchPath(const std::string& path, bool recursive = false);

        const std::vector<std::string>& getProgramNames() const { return m_programNames; }

        const std::string& getAkaiBrowseFolder() const { return m_akaiBrowseFolder; }
        void setAkaiBrowseFolder(const std::string& f)  { m_akaiBrowseFolder = f; }

        bool isAkaiIsoMode() const { return m_akaiIsoMode; }
        const std::string& getAkaiIsoPath() const { return m_akaiIsoPath; }

        int  getAkaiSliceCount() const     { return m_akaiSliceCount; }
        void setAkaiSliceCount(int count)  { m_akaiSliceCount = count; }
        int  getAkaiTuneCents() const      { return m_akaiTuneCents; }
        void setAkaiTuneCents(int cents)   { m_akaiTuneCents = cents; }

        // ── juce::AudioProcessor overrides ──────────────────────────────────
        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        const juce::String getName() const override { return "Retromulator"; }

        // ── Matrix LFO tempo sync ──────────────────────────────────────────
        // Division 0 is off. The device sends the nearest firmware LFO speed after every
        // tempo change and patch load, so the patch's own speed is replaced while synced.
        matrixLib::Device* getMatrixDevice() const;
        static int getMatrixLfoDivisionCount();
        static std::string getMatrixLfoDivisionName(int division);
        int  getMatrixLfoSync(int lfo) const { return m_matrixLfoSync[lfo & 1]; }
        void setMatrixLfoSync(int lfo, int division);
        bool hasMatrixHostTempo() const;
        bool isMatrixLfoDivisionReachable(int division) const;
        // A firmware-era session played the internal memory, which the clean core does not have.
        // True once per user when such a session found no bank patch of the same name
        bool takeMatrixMemoryNotice();
        // counts background runs that wrote "!ROM Bank 2-9" files, for the bank list to rescan
        static uint32_t getMatrixRomBankRuns();

        // ── DX7 controller setup (Function mode) ───────────────────────────
        // n: 0 wheel, 1 breath, 2 foot, 3 aftertouch. Assign bits 1=pitch 2=amp 4=EG bias
        int  getDx7CtrlRange(int n) const;
        int  getDx7CtrlAssign(int n) const;
        void setDx7Controller(int n, int range, int assign);
        // what the running engine holds (function sysex from MIDI included), else the restored values
        dx7clean::Global dx7Functions() const;

        // ── Trackermeister (tracker module player) ─────────────────────────
        // The device owns the transport: note 12 plays, 14 stops, 13 and 15 step a
        // playlist, and 24 upward start the song at order (note - 24). These mirror that
        // for the editor.
        trackerLib::Device* getTrackerDevice() const;
        bool loadTrackerModule(std::vector<uint8_t>&& data, const std::string& fileName);
        bool hasTrackerModule() const;
        std::string getTrackerModuleName() const { return m_trackerFileName; }
        // Modules are read from where they are; only the loaded one travels, in the plugin state.
        bool loadTrackerModuleFile(const std::string& filePath, bool addToRecent = true);
        // Playlist: full paths, kept in the plugin state. More than one entry is playlist
        // mode, where a song stops at its end and the next one starts, wrapping around
        // unless Stop at Playlist End is on.
        // Folders are scanned for modules and .m3u/.m3u8 files are expanded. Nothing
        // starts playing; false if no entry could be loaded.
        bool openTrackerPaths(const std::vector<std::string>& paths);
        const std::vector<std::string>& getTrackerPlaylist() const { return m_trackerPlaylist; }
        int  getTrackerPlaylistIndex() const { return m_trackerPlaylistIndex; }
        bool isTrackerPlaylistMode() const { return m_trackerPlaylist.size() > 1; }
        // Loads that entry and plays it. Entries that do not load are skipped forward.
        bool playTrackerPlaylistIndex(int index);
        bool stepTrackerPlaylist(int delta);
        bool exportTrackerPlaylist(const juce::File& m3uFile) const;
        // .m3u or .m3u8
        static bool isPlaylistFile(const juce::File& file);
        // Full paths, newest first.
        static std::vector<std::string> getRecentTrackerModules();
        static void addRecentTrackerModule(const std::string& filePath);
        void playTracker();
        void stopTracker();
        // A host playhead tempo or incoming MIDI clock. The standalone app only has the latter.
        bool hasTrackerHostTempo() const;
        bool isTrackerPlaying() const;
        // Scales the song so its initial BPM lands on the host tempo.
        bool getTrackerTempoSync() const { return m_trackerTempoSync; }
        void setTrackerTempoSync(bool enabled);
        // Off: a single song loops and a playlist wraps around. On: both stop at the end.
        // The last choice is the default for new instances, the plugin state keeps its own.
        bool getTrackerStopAtEnd() const { return m_trackerStopAtEnd; }

        // The standalone app's tempo, play and stop (or MIDI clock); null in a host and in child racks.
        StandaloneTransport* getStandaloneTransport() const { return m_transport.get(); }
        void setStandaloneBpm(double bpm);	// message thread, saved in settings.xml
        void setTrackerStopAtEnd(bool enabled);
        // Previous, next and the end of a song follow a shuffled order. Saved like Stop at End.
        bool getTrackerShuffle() const { return m_trackerShuffle; }
        void setTrackerShuffle(bool enabled);
        // On: a position key jumps when the playing pattern ends. Saved like Stop at End.
        bool getTrackerWaitPatternEnd() const { return m_trackerWaitPatternEnd; }
        // A core's own panel below the rack (CA-72) can be hidden per instance, leaving only the rack.
        bool isCorePanelHidden() const { return m_corePanelHidden.load(); }
        void setCorePanelHidden(bool hidden) { m_corePanelHidden.store(hidden); }
        void setTrackerWaitPatternEnd(bool enabled);
        // Same thread, progress and cancel as the MIDI render. 512 tap sinc, song end stops it.
        bool startTrackerRender(const juce::URL& destUrl, RenderFormat format);
        // Every playlist entry into that folder, named "01 song.wav" in playlist order.
        bool startTrackerPlaylistRender(const juce::File& folder, RenderFormat format);
        void processBpm(float bpm) override;

        // State persistence (DAW save/load)
        void getStateInformation(juce::MemoryBlock& destData) override;
        void setStateInformation(const void* data, int sizeInBytes) override;
        // Logic's AU host calls these as well as the pair above, and the base class
        // answers them from the device's own state. This processor keeps all of its
        // state in the block above, so the per-program pair would hand the device a
        // foreign payload on top of the board that was just booted. No-ops.
        void getCurrentProgramStateInformation(juce::MemoryBlock&) override {}
        void setCurrentProgramStateInformation(const void*, int) override {}

        // The boot-settled replay (bank message, 88emu part programs, touched params).
        // Driven from processBlock, not processBpm: the host only calls processBpm when it
        // supplies a playhead with a BPM, and the standalone app has no playhead at all,
        // so anything deferred to it never ran there.
        void processDeferredResend();
        // Watches program changes so the cached per-part programs follow the board.
        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;
        // Any thread but audio, nests. Returns once the core is idle; until the matching false,
        // processBlock leaves this core silent while the master chain and other racks play on.
        void suspendCore(bool suspend);
        // Kept for the CA-72's voice threads, handed to its device in processBlock.
        void audioWorkgroupContextChanged(const juce::AudioWorkgroup& _wg) override;

        bool isBooting() const { return m_isBooting.load(); }

        int getSavedEditorWidth()  const { return m_savedEditorWidth; }
        int getSavedEditorHeight() const { return m_savedEditorHeight; }
        void saveEditorSize(int w, int h) { m_savedEditorWidth = w; m_savedEditorHeight = h; }

        // Set by setStateInformation so the editor can apply the restored size
        // if it was created before the DAW called setStateInformation.
        bool consumeEditorSizeDirty()
        {
            const bool v = m_editorSizeDirty;
            m_editorSizeDirty = false;
            return v;
        }

    private:
        SynthType   m_synthType = SynthType::None;
        std::string m_romPath;
        std::unique_ptr<ParameterPool> m_paramPool;
        bool m_midiOutCore = false;
        std::atomic<bool> m_editorOnly{false};
        // Virus Multi: the part programs load into, -1 for the Single mode buffer
        std::atomic<int> m_boardLoadPart{-1};
        bool m_boardPartsActive = false;
        void boardPartsChanged();
#ifdef CUSTOM
        std::unique_ptr<board::Board> m_board;
        std::unique_ptr<board::MidiInParser> m_midiInParser;
        std::unique_ptr<fx::Chain> m_fxChain;
        std::unique_ptr<rack::RackHost> m_rackHost;
        bool m_rackChild = false;
        HeadlessProcessor* m_rackOwner = nullptr;
#ifdef RETRO_MACROS
        std::unique_ptr<macro::Engine> m_macros;
        juce::CriticalSection m_stateLock;
        static uint64_t nextMacroSerial() { static std::atomic<uint64_t> next{1}; return next++; }
        const uint64_t m_macroSerial = nextMacroSerial();
        struct MacroMidi
        {
            uint8_t size = 0;
            SynthType core = SynthType::None;
            uint8_t data[64] = {};
        };
        std::array<MacroMidi, 256> m_macroMidi;
        std::atomic<uint32_t> m_macroMidiHead{0};
        std::atomic<uint32_t> m_macroMidiTail{0};
        void drainMacroMidi(juce::MidiBuffer& midi);
#endif
        std::atomic<int> m_coreLatencySamples{0};
        // Expires with this processor, so a deferred rack restore can tell it is gone.
        std::shared_ptr<bool> m_rackAlive = std::make_shared<bool>(true);
        // Racks restored off the message thread, saved as they are until applied there.
        std::mutex m_pendingRacksLock;
        std::vector<uint8_t> m_pendingRacks;
        bool m_racksPending = false;
        uint32_t m_racksSeq = 0;
        void restoreRacks(std::vector<uint8_t>&& racks);

        void prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock) override;
        void releaseResources() override;
        void updateLatencySamples() override;
#endif

        // GUI size saved/restored across DAW sessions and settings.xml
        int  m_savedEditorWidth  = 0;
        int  m_savedEditorHeight = 0;
        bool m_editorSizeDirty   = false; // true after setStateInformation restores a size

        // Board this instance's session asked for, -1 when it did not name one. Held per
        // instance so a restore never writes SynthFactory's shared board: an AU host
        // restores several instances at once and they would overwrite each other's.
        int m_restoredEmu88Model = -1;

        void loadEditorSizeFromSettings();
        void saveEditorSizeToSettings(int w, int h);

        std::string m_sysexFilePath;   // path to the last loaded sysex file (in data folder)
        std::string m_patchName;       // human-readable patch name
        std::string m_akaiBrowseFolder; // Akai browse-folder path (empty = not in browse mode)
        int m_akaiSliceCount = 0;       // 0 = root play, 4/8/16/32 = auto-sliced
        int m_akaiTuneCents  = 0;       // CC20 global tuning in cents
        bool m_akaiIsoMode   = false;   // true when an Akai ISO is loaded
        std::string m_akaiIsoPath;      // path to loaded ISO/BIN/CUE file
        std::vector<uint8_t> m_sysexData; // raw sysex bytes of the loaded file

        // Split messages from the loaded bank; index into it for program selection.
        std::vector<synthLib::SysexBuffer> m_bankMessages;
        std::vector<std::string> m_programNames; // extracted name for each program slot
#ifdef CUSTOM
        int m_hostedBank = -1;   // OPL: the folder m_programNames lists
        // Read on the message thread, as the license check touches files. Unregistered,
        // Discovery plays live but does not bounce.
        std::atomic<bool> m_registered{true};
#endif
        int m_currentProgram = 0;
        int m_bankStride     = 1; // messages per logical program (>1 for JE-8086)

        // 88emu is multitimbral: each part keeps its own tone, so switching parts must
        // restore that part's program rather than reset the view to 0.
        std::array<int, 16> m_emu88PartPrograms{};
        // Bank select per part, as last seen on the wire. A GS variation tone is a bank,
        // not a program, so restoring the program alone brings back the capital tone.
        std::array<int, 16> m_emu88PartBankMsb{};
        std::array<int, 16> m_emu88PartBankLsb{};
        // GS "Use For Rhythm Part" (DT1 at 40 1x 15) per part: 0 melodic, 1-2 a drum map.
        // Part 10 boots as a drum part, the rest melodic, and a song may move that around,
        // so the tone list follows this rather than assuming channel 10.
        // Index 9 is part 10, which boots as the drum part on every GS board.
        std::array<int, 16> m_emu88PartRhythm{0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0};

        // Demo sequence. Armed from the message thread, consumed by the audio thread.
        // The programs the borrowed parts had when it was armed, one per demo channel,
        // snapshotted so the audio thread never reads the message thread's cache.
        // One entry per channel in g_demoChannels, in the same order.
        std::array<int, 5> m_demoSeqRestore{};
        std::atomic<bool> m_demoSeqArmed{false};
        bool     m_demoSeqRunning = false;
        uint64_t m_demoSeqSamples = 0;   // samples elapsed since the sequence started
        size_t   m_demoSeqIndex   = 0;
        void processDemoSequence(uint32_t numSamples, double sampleRate);
        // Hands the parts the demo borrowed back to their cached programs.
        void restoreDemoSequenceParts(uint32_t offset);

        // ── MIDI file playback ──────────────────────────────────────────────
        // The file's own bytes, kept for the plugin state, and the parsed events the
        // audio thread plays. Both are written on the message thread only while
        // playback is stopped, so the audio thread can read them without a lock.
        std::vector<uint8_t> m_midiFileData;
        std::string          m_midiFileName;
        struct MidiSongEvent
        {
            double seconds;
            std::vector<uint8_t> bytes;
            uint8_t port;
        };
        std::vector<MidiSongEvent> m_midiSongEvents;

        enum class MidiPlayState : uint8_t { Stopped, LeadIn, Playing };
        std::atomic<MidiPlayState> m_midiPlayState{MidiPlayState::Stopped};
        std::atomic<bool> m_midiPlayRequest{false};
        std::atomic<bool> m_midiStopRequest{false};
        // Negative while the lead-in runs, so a song's opening reset has time to settle
        // before its first event. See resetMidiModule.
        double m_midiPlayPos   = 0.0;
        size_t m_midiEventIndex = 0;
        void processMidiFile(uint32_t numSamples, double sampleRate);
        // Per-channel note activity for the editor's meter, 0..1 in fixed point so the
        // whole row is lock-free. Written by the audio thread only.
        std::array<std::atomic<uint16_t>, 16> m_midiChannelLevels{};

#ifdef RETRO_FREEZE
        std::unique_ptr<std::thread> m_freezeThread;
        std::atomic<bool>  m_freezeBusy{false};     // start until the result is in, player load included
        std::atomic<bool>  m_freezeLive{false};     // processBlock stays silent, the freeze thread drives the chain
        std::atomic<bool>  m_freezeCancel{false};
        std::atomic<float> m_freezeProgress{0.0f};
        std::atomic<double> m_lastHostBpm{120.0};
        std::unique_ptr<juce::AudioPlayHead> m_freezePlayHead;
        juce::String m_freezeResult;
        double m_freezeDelaySeconds = 0.0;
        // The frozen player, swapped under the lock on the message thread, tried by processBlock.
        std::unique_ptr<freeze::Player> m_frozenPlayer;
        juce::SpinLock m_frozenLock;
        std::atomic<bool> m_frozen{false};
        std::atomic<bool> m_frozenNotesOff{false};
        bool installFrozen(const juce::File& zbp, double delaySeconds);
        void dropFrozen();
        // Spare copies of this setup that render zones in parallel. Never seen by host, editor or racks.
        using FreezeClones = std::vector<std::unique_ptr<HeadlessProcessor>>;
        bool m_freezeClone = false;
        int  freezeSpareCount(const std::vector<rack::RackMix>& mixes, int zones) const;
        std::unique_ptr<HeadlessProcessor> createFreezeClone(const juce::MemoryBlock& state, double sampleRate, int blockSize);
        void runFreeze(int quality, std::vector<freeze::KeySplit> splits, int keyLow, int keyHigh,
                       int channel, int octave, freeze::Program program, juce::File dest,
                       std::shared_ptr<FreezeClones> clones);
        void finishFreeze(const juce::String& result);
        void stopFreezeThread();
        void setFreezeOffline(bool offline);
        int  freezeLatencySamples() const;   // latency before the master fx chain
        bool renderFreezeBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi);
        // Processor::processBlock without the host playhead, which is only valid inside the host's callback.
        void processFreezeCore(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi);
#endif

        // Offline render, on its own thread with live audio suspended.
        std::unique_ptr<std::thread> m_renderThread;
        std::atomic<bool>  m_renderActive{false};
        std::atomic<bool>  m_renderCancel{false};
        std::atomic<float> m_renderProgress{0.0f};
        void renderMidiToWav(const juce::URL& destUrl, RenderFormat format);
        void renderMidiPlaylist(const juce::File& folder, RenderFormat format);
        void renderMidiSong(const std::vector<MidiSongEvent>& events, const juce::URL& destUrl, RenderFormat format,
                            float progressStart, float progressSpan);
        void beginMidiRender();
        void endMidiRender();
        void renderTrackerToWav(const juce::URL& destUrl, RenderFormat format);
        void renderTrackerPlaylist(const juce::File& folder, RenderFormat format);
        // One song of a render. The caller brackets it with begin/endTrackerRender.
        void renderTrackerSong(const juce::URL& destUrl, RenderFormat format, float progressStart, float progressSpan);
        bool beginTrackerRender();
        void endTrackerRender();
        bool m_trackerRenderSync = false;
        // Encodes if asked, then copies the finished render out to the picked location.
        void deliverRender(const juce::File& wavFile, const juce::URL& destUrl, RenderFormat format);

        std::vector<uint8_t> m_trackerFileData;
        std::string          m_trackerFileName;
        bool                 m_trackerTempoSync = false;
        std::atomic<int>     m_matrixLfoSync[2] = {0, 0};
        std::atomic<int>     m_matrixLfoLastSync[2] = {0, 0};   // the division the board's Sync switch turns back on
        std::vector<uint8_t> m_matrixCoreState;                  // the session's core state, saved again while editor only
        std::atomic<bool>    m_matrixMemoryNotice{false};
        // loads the Matrix folder bank holding a patch of that name, the one at _program first
        bool restoreMatrixPatchByName(const std::string& name, int program);
        void applyMatrixLfoSync();
        dx7clean::Global     m_dx7Fn;
        void applyDx7Controllers(synthLib::Device* dev);
        bool                 m_trackerStopAtEnd = false;
        std::unique_ptr<StandaloneTransport> m_transport;
        bool                 m_trackerShuffle = false;
        bool                 m_trackerWaitPatternEnd = true;
        std::atomic<bool>    m_corePanelHidden { false };
        void reloadTrackerModule();
        void applyTrackerStopAtEnd();

        std::vector<std::string> m_trackerPlaylist;
        int                      m_trackerPlaylistIndex = 0;
        PlaylistOrder            m_trackerOrder;
        // index < 0: the first entry of the play order, random when shuffled.
        void setTrackerPlaylist(std::vector<std::string>&& paths, int index);
        // A position in the play order. Entries that fail to load are skipped in direction.
        bool loadTrackerPlaylistPosition(int position, int direction);
        std::vector<std::string> m_midiPlaylist;
        int                      m_midiPlaylistIndex = 0;
        PlaylistOrder            m_midiOrder;
        bool                     m_midiShuffle = false;
        bool                     m_midiStopAtEnd = false;
        std::atomic<bool>        m_midiPlaylistActive{false};   // read by the audio thread
        std::atomic<bool>        m_midiSongFinished{false};
        std::atomic<int>         m_midiPlaylistStep{0};
        void setMidiPlaylist(std::vector<std::string>&& paths, int index);
        bool loadMidiPlaylistPosition(int position, int direction);

        // Matrix: CC0/CC32 pick the bank file (sorted like the bank combo), a program change
        // then loads it and the program on the message thread. Encoded (bank + 1) << 8 | program.
        std::atomic<int> m_matrixBankSelect{-1};
        std::atomic<int> m_matrixPendingProgram{-1};
        void filterMatrixProgramChanges(juce::MidiBuffer& midi);
        void applyMatrixProgramChange();
        // Tracker: the F0/G0 keys moved a loop point, the host parameters follow.
        void syncTrackerLoopParams();
        // Audio thread MIDI that has to be handled on the message thread.
        struct CoreAsync;
        std::unique_ptr<CoreAsync> m_coreAsync;

        // Message thread: moves either playlist on when its song ends or a note asks.
        struct PlaylistTimer;
        std::unique_ptr<PlaylistTimer> m_playlistTimer;
        void onPlaylistTimer();
        void updatePlaylistTimer();
        // JUCE has no MP3 encoder (MP3AudioFormat::createWriterFor is a stub), so the
        // rendered WAV is converted by libmp3lame, compiled in. See Mp3Encoder.h.
        // All-notes-off, controller reset, audible volume and a GS reset on every
        // channel. A song's tail can leave the board muted, so note-offs alone are not
        // enough to hand it back playable.
        void resetMidiModule(uint32_t offset);

        // Both name lists of the loaded board, cached because the host asks for parameter
        // text far too often to re-read the ROM each time. Rebuilt on boot and ROM switch.
        std::vector<std::string> m_emu88ToneNames;
        std::vector<std::string> m_emu88KitNames;
        // Board the two lists above were read from, or -1 when nothing is cached. An
        // async boot names the board before its device exists, so the cache is keyed by
        // model rather than by "not empty": a switch must not leave the old board's
        // names in place.
        int m_emu88NamesModel = -1;
        void cacheEmu88Names();

        // Send stride messages starting at index*stride to the device.
        void sendBankMessage(int index);
        // Points the host slots and the board at a bank program without sending it.
        void syncParamsToProgram(int index);
        // The loaded patch is the reference again: board edits made on top are dropped.
        void clearBoardEdits();

        // Copy a sysex file to the synth data folder. Returns the destination path.
        std::string copySysexToDataFolder(const std::string& sourcePath);

    public:
        // Detect whether a set of sysex messages are Virus ABC or TI presets.
        // Returns VirusABC, VirusTI, or None if not Virus sysex.
        static SynthType detectVirusType(const std::vector<synthLib::SysexBuffer>& messages);

        // Copy a sysex file to the *other* Virus variant's data folder.
        // Returns the destination path, or empty on failure.
        static std::string copySysexToFolder(const std::string& sourcePath, SynthType targetType);

        // Set when a bank message needs to be re-sent once the DSP has warmed up.
        // Consumed by processDeferredResend (called each audio block) after setSynthType.
        // m_deviceBooted: once true, the boot-delay resend is never re-armed.
        std::atomic<bool> m_isBooting{false};
        // Held by processBlock around the core; suspendCore takes it to wait for that block.
        juce::CriticalSection m_coreLock;
        std::atomic<int> m_coreSuspended{0};
        void processCore(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi);
        // processBlock's body after the lock: racks, core and master fx chain.
        void processChain(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, bool coreRuns,
                          juce::AudioPlayHead* playHead, bool nonRealtime, bool masterFx = true);
        juce::AudioWorkgroup m_audioWorkgroup;
        juce::SpinLock m_audioWorkgroupLock;
        std::atomic<bool> m_shuttingDown{false};
        std::unique_ptr<std::thread> m_bootThread;
        void joinBootThread();
        std::atomic<bool> m_pendingResend{false};
        int m_resendBlocksRemaining = 0;
        bool m_deviceBooted = false;

        // 88emu: replay the per-part programs once the freshly booted board accepts MIDI.
        std::atomic<bool> m_pendingEmu88PartResend{false};
        // Set on the audio thread when incoming MIDI changed a part's program; the UI
        // timer picks it up and refreshes the parameters.
        std::atomic<bool> m_emu88PartProgramDirty{false};
        // The audio thread changed what the shown part's programs are called: it became a
        // drum part (or stopped being one), or its variation moved, so the tone list is
        // rebuilt on the message thread, which is the only one allowed to touch it.
        std::atomic<bool> m_emu88ToneListDirty{false};
    };
}
