// The game's sound driver (sound_driver.h): EA's MultiStream 5.2, from its decompiled source (src/iop/stream.c, byte-exact with the
// PS2's STREAM.IRX). The functions, the variables and the numbers of the states are that source's, the behaviour is too, its oddities
// included: those that matter are marked "as the PS2's". Left out is what the game never asks for and the port has no use of: a stream
// of plain PCM (commands 69 70 72 75 76 77 79), DTS, and files of the developers' own computer (host0:).
//
// How it works. A packet (AdpcmSetParam) changes the tables and the chip; then the driver makes a pass (pass(), the body of the thread
// StreamADPCM): it looks where each stream's voice plays and, when a half of its buffer has been played, asks for the next piece. The game
// reads its files itself: the wanted piece stands in the answer (EXT_LD_*), the game reads it, copies it here (sound_driver_data) and says so
// in command 9 of a later packet. A pass is made after each packet, at each tick, and when the chip has taken a block of data.
//
// On the PS2 the chip and the disc say "done" by an interrupt, which waits while the driver is busy; here deliver() is that moment.
#include "sound_driver.h"

#include "disc.h"
#include "iop.h"
#include "libsd.h"
#include "spu2.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <timeapi.h>
#endif

namespace {

// ---- the driver's memory ----
// The second processor's 2 MB: the streams' buffers and the tables, at the addresses the PS2's driver gets them at (the game is told them,
// and sends its data there).
const u32 MEM_SIZE = 0x200000;
alignas(16) u8 g_mem[MEM_SIZE];

u8 &mem8(u32 a) { return g_mem[a & (MEM_SIZE - 1)]; }
u32 mem32(u32 a)
{
    u32 v;
    memcpy(&v, g_mem + (a & (MEM_SIZE - 4)), sizeof v);
    return v;
}
bool mem_holds(u32 a, u32 size) { return a < MEM_SIZE && size <= MEM_SIZE - a; }

const u32 HEAP_START = 0x8B000, HEAP_END = 0x1F0000;    // below it the driver's own code and data, above it the system's
std::map<u32, u32> g_blocks;                            // start, size

// the first gap that is large enough, in pieces of 256 bytes; 0 when there is none
u32 AllocSysMemory(u32 size)
{
    size = (size + 255) & ~255u;
    u32 at = HEAP_START;
    for (const auto &b : g_blocks) {
        if (b.first >= at + size) break;
        at = b.first + b.second;
    }
    if (at + size > HEAP_END) return 0;
    g_blocks[at] = size;
    return at;
}
void FreeSysMemory(u32 at) { g_blocks.erase(at); }

u32 QueryMaxFreeMemSize()
{
    u32 best = 0, at = HEAP_START;
    for (const auto &b : g_blocks) {
        if (b.first > at && b.first - at > best) best = b.first - at;
        at = b.first + b.second;
    }
    return HEAP_END > at && HEAP_END - at > best ? HEAP_END - at : best;
}

// ---- its tables ----
const int CHANNELS = 48, STREAMS = 48;      // the chip's voices (24 a core), and the streams there is room for

// where a stream's file goes (ResidentFlag)
enum { TO_VOICE = 0, TO_IOP = 125, TO_EE = 126, TO_SPU = 127 };     // played; the driver's memory; the game's; the chip's (a bank)

struct STREAMDATA {
    u32 SPUAddress, IOPAddress, IOPBufferSize, IOPBufferHalfSize, IOPCurrentRemainder, IOPCurrentAddress;
    u32 FileSize, FileStart, FileRemainder, FileSeek, PlayOffset;
    u8 Status;              // 1: in use
    u8 iStatus;             // 2 asked for, 5 the first piece on its way, 6 its second half to go to the chip, 1 ready to sound, 7 the next piece on its way,
                            // 0 plays, 3 none
    u8 ResidentFlag;
    u8 PlayingHalf;         // the half of the buffer that is to be played out next: 0, 1; 2 the file is shorter than a buffer; 3 its end is there
    u8 SPUChannel;
    u8 LoopInfo;            // 0 goes round and round, 1 once, 2 once and the end has been read
    s16 VolL, VolR, Pitch;
    u16 FileID;
    u32 SectorStart;
    int SPUCurrent, KeyStat, AR;
    int USR_SPUChannel;     // USR_: as the game asked, until the stream begins
    u32 USR_StrID;
    int USR_Pitch, USR_LInfo, USR_AR;
    u32 AllocSize, AllocHalfSize, MaxSize, AllocSPUAddress;
    int Error, Source;
    u16 ChainList[9];       // the files played one after another: the stream's own and up to 8 more
    u32 ChainFileSeek[9], ChainFileSize[9], ChainPlaySize[9];
    u16 ChainPos;
    u8 ChainCount;
    u8 ParentChildFlag;     // several channels from one file: 1 the stream that reads it, 2 one that takes its track from there
    u8 TransCounter;
    int ParentStream;       // -1: on its own
    u32 IntTransOffset, IntTransSize;
    u8 IntKeyOn;
    u32 core0, core1;
    s8 AllowKON;            // 1: hold the sound until SOUND_StreamAllowKeyOn
    u32 LastTranSize, LastBufferSize, FilePlaySize, TempSeek, TempFileSize, TempPlaySize;
    u8 MemoryAllocated;
    s8 KeyOffFlag;          // the voice goes on from the stream before, no new note
    s8 LoadSource;          // 1: the game reads the file, 0: the driver
    u8 MIBEnd;
    u32 MIBLoop, MIBAddress, LastLoadAddress;
    u16 SPUChannel2, VolL2, VolR2, Ch2Flag;     // a second voice with the same sound
    u32 TranSize;
    u8 VAGPitch;
};

struct ADPCMFILE {
    u32 ID, size, offset, PlayOffset, PlaySize, lsn;
    int Source;             // 1: the disc
    u32 FileName;
    u16 MIBTracks;
};

struct ADPCM_SPOTINFO {
    u32 ID, SPUAddress;
};

typedef void (*cdFunc)();

u32 MAX_ADPCM_FILES, MAX_SPOT_FX, FILE_COUNTER;
bool SPOTFX_List_Allocated, ADPCM_FileList_Allocated;
ADPCM_SPOTINFO *JSPOTFX;
ADPCMFILE *JADPCM;
u32 g_ReverbChans[2];
int CurrentReverb[2];
u32 CurrentReverbAddr[2] = {0xfffff, 0xfffff}, CurrentReverbSize[2];
u32 SOUND_FILE_LSN, SOUND_FILE_SIZE, SOUND_FILE_SOURCE, SOUND_FILE_COUNT;
int MyCounter, LoadEECounter;
int E_CDErrorCheck, I_CDErrorCheck;
u32 MaxIOPRAM;
int UserMaxStreams;
int LastLoadCheck;
int StereoStarted, StereoChan1, StereoChan2;
u32 StereoPitch;
bool LenTest;
bool SPU_DMA_TRANS_FLAG;            // the chip is taking a block of a stream
bool USR_HALT_MULTISTREAM;
int IOPRequestLoad = -1;            // the stream that wants data, -1 none
int StreamBusy;
int Cntr1;
int LoadFromEE = 0xffff;            // the stream the game has data for, as command 9 says; 0xffff none
u8 CDCheck;
bool CD_IDLE = true, CD_EVENT_OCCURED;
u8 SPU_KeyStatus[CHANNELS];         // 0 free, 1 sounds, 2 a stream's that has not begun, 3 begun this moment
s16 SPU_VolL[CHANNELS], SPU_VolR[CHANNELS];
int SPU_VolFade0, SPU_VolFade1;     // the voices whose volume glides, a bit each
s16 SPU_VolFade[CHANNELS], SPU_VolSetL[CHANNELS], SPU_VolSetR[CHANNELS];
int SPU_LoopCounter[CHANNELS];
u16 SPU_PausePitch[CHANNELS], SPU_CDError[CHANNELS];
u8 EXTERNAL_CDLOAD;                 // 1: the game reads the files (it always does: bSnd_Initialize)
bool EXTERNAL_CDLOAD_FLAG = true;   // false while the request to the game is being made
u32 EXT_LD_IOP_ADDR, EXT_LD_SIZE;   // EXT_LD_: the request, for the answer
int EXT_LD_CNTR;
u32 EXT_LD_DEST, EXT_LD_CHAIN_COUNT, EXT_LD_CHAIN_POS, EXT_LD_SEEK[9], EXT_LD_ID[9], EXT_LD_PLAYSIZE[9], EXT_LD_LSN[9], EXT_LD_REMAIN, EXT_LD_OFFSET;
u32 SOUND_KeyOnBitmask[2];
int SOUND_SFXAllowKeyOn;
u32 EE_TranCount, EE_LastTranSize;
u32 SOUND_WaitEEAddress, SOUND_WaitCounter;
int aret[2048];                     // the answer
u32 StreamMemoryEnd, StreamEEAddress, StreamIOPAddress;
STREAMDATA StreamBuffer[STREAMS];
u8 SOUND_PauseStreamCheck[CHANNELS];

// the piece that is being read (cd_)
u8 cd_buffer[2048];
int cd_stage, cd_startsec, cd_readptr, cd_writeptr, cd_datalen, cd_filelen, cd_stream, cd_readlen, cd_localstart, cd_source;
u32 cd_jdatalen;
bool cd_localcopy;
cdFunc cd_func, endfunc_load;

// a stream as it was before its last request, to ask again after a fault of the disc (CD_ERR_)
u8 CD_ERR_PlayingHalf, CD_ERR_iStatus, CD_ERR_Stream;
u16 CD_ERR_ChainPos, CD_ERR_FileID;
u32 CD_ERR_FileSeek, CD_ERR_SPUAddress, CD_ERR_FileRemainder, CD_ERR_FileSize, CD_ERR_SectorStart, CD_ERR_IOPCurrentAddress, CD_ERR_IOPCurrentRemainder,
    CD_ERR_TransCounter;

// ---- "done" from the chip and the disc ----
bool g_running;                     // SOUND_InitStreamData has been called: passes are made
bool g_wake;                        // a pass is due (the thread's semaphore, which counts to one)
bool g_spu_done, g_disc_done;       // the chip has taken its block, the disc has read or found its place: not heard yet
bool g_spu_heard, g_disc_heard;     // the driver wants to hear of it

// How many were heard, 0 to 2. Each asks for a pass.
int deliver()
{
    int heard = 0;
    if (g_spu_done) {
        g_spu_done = false;
        SPU_DMA_TRANS_FLAG = false;
        heard++;
    }
    if (g_disc_done) {
        g_disc_done = false;
        if (cd_stage != 0) CD_EVENT_OCCURED = true, heard++;
    }
    if (heard) g_wake = true;
    return heard;
}

// The PS2's waits 40 microseconds for the chip to take a key on or off. The chip here needs no time; what the wait let through comes through.
void SOUND_DelayKeyOnOff() { deliver(); }

// ---- small things ----
int SOUND_GetCore(int Channel) { return Channel / 24; }
int SOUND_GetSPUChannel(int Channel) { return Channel % 24; }
u16 voice_of(int Channel) { return (u16)SD_VOICE(SOUND_GetCore(Channel), SOUND_GetSPUChannel(Channel)); }
u32 voice_bit(int Channel) { return 1u << SOUND_GetSPUChannel(Channel); }

// 0: a stream the game may use
int SOUND_CheckStream(int stream) { return stream >= UserMaxStreams ? -1 : 0; }

// between the driver and the game's memory (its main memory in one go; elsewhere, where the game never has a sound, byte by byte)
void data_from_ee(void *to, u32 from, u32 size)
{
    if (from < 0x10000000 && size <= 0x10000000 - from) {
        memcpy(to, host(from), size);
        return;
    }
    for (u32 k = 0; k < size; k++) ((u8 *)to)[k] = LB(from + k);
}

void SOUND_TransferDataToEE(const void *from, u32 to, u32 size)
{
    if (to < 0x10000000 && size <= 0x10000000 - to) {
        memcpy(host(to), from, size);
        return;
    }
    for (u32 k = 0; k < size; k++) SB(to + k, ((const u8 *)from)[k]);
}

int GetFileID(int ID)
{
    for (u32 a = 0; a < MAX_ADPCM_FILES; a++)
        if (JADPCM[a].ID == (u32)ID) return (int)a;
    return -1;
}

// a file of the table; an empty one for -1, as the PS2's finds before the table
const ADPCMFILE &file_at(int index)
{
    static const ADPCMFILE none = {};
    return index < 0 ? none : JADPCM[index];
}

// ---- voices ----
void SOUND_SetChannelVolume(int Channel, int VolL, int VolR)
{
    SPU_VolL[Channel] = SPU_VolSetL[Channel] = (s16)VolL;
    SPU_VolR[Channel] = SPU_VolSetR[Channel] = (s16)VolR;
    (SOUND_GetCore(Channel) ? SPU_VolFade1 : SPU_VolFade0) &= ~voice_bit(Channel);
    SPU_VolFade[Channel] = 0;
    sceSdSetParam(voice_of(Channel) | SD_VP_VOLL, (u16)VolL);
    sceSdSetParam(voice_of(Channel) | SD_VP_VOLR, (u16)VolR);
}

void SOUND_SetSmoothChannelVolume(int Channel, int VolL, int VolR, int dur)
{
    if (VolL == SPU_VolL[Channel]) {        // the left one alone, as the PS2's
        SOUND_SetChannelVolume(Channel, VolL, VolR);
        return;
    }
    SPU_VolL[Channel] = SPU_VolSetL[Channel] = (s16)VolL;
    SPU_VolR[Channel] = SPU_VolSetR[Channel] = (s16)VolR;
    (SOUND_GetCore(Channel) ? SPU_VolFade1 : SPU_VolFade0) |= voice_bit(Channel);
    SPU_VolFade[Channel] = dur <= 0 ? 1 : (s16)dur;
}

// One side of a volume on its way to `Vol`: the chip's own slide, at the rate that covers the distance in about a tick. A volume of 0x4000 and more is
// that of the turned-over wave; false when the two are of different kinds.
bool glide(u16 entry, int Vol, int OldVol)
{
    static const u16 VolFadeTable[16] = {48, 47, 46, 44, 42, 41, 40, 39, 38, 37, 36, 35, 34, 33, 32, 32};
    static const u16 VolFadeTableFine[16] = {90, 80, 67, 66, 65, 64, 64, 63, 62, 61, 60, 58, 57, 56, 54, 51};
    if ((Vol & 0x4000) != (OldVol & 0x4000)) return false;
    const bool turned = Vol >= 0x4000;
    const int Delta = turned ? (Vol & 0x3fff) - (OldVol & 0x3fff) : Vol - OldVol;
    const int size = abs(Delta);
    const u16 rate = size >> 10 ? VolFadeTable[(size >> 10) & 15] : VolFadeTableFine[size >> 6];
    sceSdSetParam(entry, rate | ((Delta >= 0) != turned ? 0x8000 : 0xa000) | (turned ? 0x1000 : 0));
    return true;
}

void UpdateSetChannelVolume(int Channel, int VolL, int VolR)
{
    const u16 voice = voice_of(Channel);
    const int OldVolL = sceSdGetParam(voice | SD_VP_VOLXL) >> 1, OldVolR = sceSdGetParam(voice | SD_VP_VOLXR) >> 1;
    if (!glide(voice | SD_VP_VOLL, VolL, OldVolL)) SOUND_SetChannelVolume(Channel, VolL, VolR);
    if (!glide(voice | SD_VP_VOLR, VolR, OldVolR)) SOUND_SetChannelVolume(Channel, VolL, VolR);     // both sides, as the PS2's
}

void UpdateVolumes()
{
    for (int Channel = 0; Channel < CHANNELS; Channel++) {
        if (!((Channel < 24 ? SPU_VolFade0 : SPU_VolFade1) >> SOUND_GetSPUChannel(Channel) & 1)) continue;
        if (SPU_VolFade[Channel]-- <= 0) SOUND_SetChannelVolume(Channel, SPU_VolSetL[Channel], SPU_VolSetR[Channel]);
        else UpdateSetChannelVolume(Channel, SPU_VolSetL[Channel], SPU_VolSetR[Channel]);
    }
}

void SOUND_SetChannelPitch(int Channel, int Pitch)
{
    int a = 0;
    while (a < UserMaxStreams && StreamBuffer[a].SPUChannel != Channel) a++;
    const bool bFound = a < UserMaxStreams;
    // a voice a stream is about to take is marked 2 before the stream has it: the stream after the last then, as the PS2's
    if ((bFound && SPU_KeyStatus[Channel] == 1) || SPU_KeyStatus[Channel] == 2) {
        StreamBuffer[a].Pitch = (s16)Pitch;
        StreamBuffer[a].USR_Pitch = Pitch;
    }
    sceSdSetParam(voice_of(Channel) | SD_VP_PITCH, (u16)Pitch);
    SPU_PausePitch[Channel] = (u16)Pitch;
}

void SetVoiceData(int Channel, int Pitch, int VolL, int VolR, u32 SPUAddress, int AR)
{
    const int attack = (AR & 0xff) << 8 | 0xff, release = AR >> 8 | 0x1fc0;
    if (VolL != -1 && VolR != -1) SOUND_SetChannelVolume(Channel, VolL, VolR);
    SOUND_SetChannelPitch(Channel, Pitch);
    sceSdSetParam(voice_of(Channel) | SD_VP_ADSR1, (u16)attack);
    sceSdSetParam(voice_of(Channel) | SD_VP_ADSR2, (u16)release);
    sceSdSetAddr(voice_of(Channel) | SD_VA_SSA, SPUAddress);
}

void key_on(int core, u32 voices) { sceSdSetSwitch((u16)(core | SD_S_KON), voices); }
void key_off(int core, u32 voices) { sceSdSetSwitch((u16)(core | SD_S_KOFF), voices); }

// ---- stopping ----
void StopStream(int Ch, int KeyOffFlag)
{
    STREAMDATA &s = StreamBuffer[Ch];
    if (s.Status == 0) return;
    if (IOPRequestLoad == Ch) {
        IOPRequestLoad = -1;
        StreamBusy = 0;
    }
    const int SPUChan = s.iStatus == 2 ? s.USR_SPUChannel : s.SPUChannel;
    s.Status = 0;
    s.ParentChildFlag = 0;
    s.ParentStream = -1;
    s.iStatus = 3;
    s.IntKeyOn = 0;
    s.AllowKON = 0;
    s.Error = 0;
    if (s.ResidentFlag != TO_VOICE) return;
    SPU_LoopCounter[SPUChan] = 0;
    if (KeyOffFlag != 0) return;
    SPU_CDError[SPUChan] = 0;
    SOUND_SetChannelPitch(SPUChan, 0);
    const int core = SOUND_GetCore(SPUChan);
    u32 skoff = voice_bit(SPUChan);
    if (s.Ch2Flag != 0) {
        SPU_KeyStatus[s.SPUChannel2] = 0;
        const int core2 = SOUND_GetCore(s.SPUChannel2);
        s.Ch2Flag = 0;
        if (core2 == core) {
            skoff |= voice_bit(s.SPUChannel2);
        } else {
            key_off(core2, voice_bit(s.SPUChannel2));
            sceSdSetParam(voice_of(s.SPUChannel2) | SD_VP_ADSR2, 0x1fc0);
        }
    }
    key_off(core, skoff);
    sceSdSetParam(voice_of(SPUChan) | SD_VP_ADSR2, 0x1fc0);
    SPU_KeyStatus[SPUChan] = 0;
    SOUND_DelayKeyOnOff();
}

// a stream by its number, or by its voice's: voice + 64
void SOUND_StopStream(int i, int KeyOffFlag)
{
    int ch = -1;
    if (i >= 64) {
        const int spuch = i & 0x3f;
        for (int a = 0; a < UserMaxStreams && ch == -1; a++) {
            const STREAMDATA &s = StreamBuffer[a];
            if (s.Status == 1 && s.ResidentFlag == TO_VOICE && (s.iStatus == 2 ? s.USR_SPUChannel : s.SPUChannel) == spuch) ch = a;
        }
    } else if (i < STREAMS) {
        ch = i;
    }
    if (ch < 0) return;
    if (StreamBuffer[ch].ParentStream == ch) {
        for (int a = 0; a < UserMaxStreams; a++)
            if (ch == StreamBuffer[a].ParentStream) StopStream(a, KeyOffFlag);
    } else {
        StopStream(ch, KeyOffFlag);
    }
}

// ---- starting ----
// what of the file at `StreamID` of the table: 0 for the request, 2 when the stream begins, 1 for the next file of a chain
int OpenADPCMFile(int Stream, int StreamID, int tempflag)
{
    const ADPCMFILE &File = file_at(StreamID);
    STREAMDATA &s = StreamBuffer[Stream];
    if (tempflag == 0) {
        s.TempSeek = File.PlayOffset;
        s.TempFileSize = File.size;
        s.TempPlaySize = File.PlaySize;
    } else {
        if (tempflag == 1) {
            s.FileSeek = s.FileStart = File.PlayOffset;
            s.FilePlaySize = s.FileRemainder = File.PlaySize;
            s.FileSize = File.size;
        }
        s.SectorStart = File.lsn;
        s.Source = File.Source;
    }
    return File.size == 0;
}

// the first file of the chain is the stream's own
void begin_file(STREAMDATA &s, int FileID)
{
    s.ChainPos = 0;
    s.ChainList[0] = (u16)FileID;
    s.ChainFileSeek[0] = s.FileSeek;
    s.ChainPlaySize[0] = s.FileRemainder;
    s.ChainFileSize[0] = s.FileSize;
}

// Does [Address, Address + Size) keep out of the effects' memory, at the end of the chip's? -1: no
int SOUND_CheckSPUMemory(u32 Address, u32 Size)
{
    const u32 end = Address + Size;
    if (end > 0x1fffff) return -1;
    for (int i = 0; i < 2; i++) {
        if (CurrentReverbSize[i] == 0) continue;
        const u32 last = CurrentReverbAddr[i], revaddr = last - CurrentReverbSize[i] + 1;
        if ((Address <= revaddr && end > revaddr) || (Address >= revaddr && Address <= last) || (Address <= revaddr && end > last)) return -1;
    }
    return 0;
}

int SOUND_PlayStream(int SPUChannel, int VolL, int VolR, int FileID, int Pitch, int LoopInfo, int AR)
{
    if (FILE_COUNTER == 0) return -1;
    const int S = SPUChannel >> 8 & 0xff;
    SPUChannel &= 0xff;
    const s8 KeyOffFlag = AR >> 15 & 1;
    AR &= 0x7fff;
    SOUND_StopStream(S, KeyOffFlag);
    if (SOUND_CheckStream(S) != 0 || SPUChannel >= CHANNELS) return -2;

    STREAMDATA &s = StreamBuffer[S];
    if (LoopInfo == TO_EE) {
        SPUChannel = 0;
        s.SPUAddress = StreamEEAddress;
    }
    s.ResidentFlag = LoopInfo == TO_EE || LoopInfo == TO_IOP || LoopInfo == TO_SPU ? LoopInfo : TO_VOICE;
    s.iStatus = 2;
    s.KeyOffFlag = KeyOffFlag;
    s.ChainCount = 0;
    s.USR_SPUChannel = SPUChannel;
    s.IntTransOffset = 0;
    SPU_VolL[SPUChannel] = (s16)VolL;
    SPU_VolR[SPUChannel] = (s16)VolR;
    s.USR_StrID = FileID;
    s.USR_LInfo = LoopInfo;
    s.USR_AR = AR;
    if (s.ResidentFlag == TO_VOICE) {
        if (KeyOffFlag == 0) SPU_PausePitch[SPUChannel] = (u16)Pitch;
        s.Pitch = (s16)SPU_PausePitch[SPUChannel];
    }
    s.MIBEnd = 0;
    s.MIBLoop = 0;
    s.ParentChildFlag = 0;
    s.TransCounter = 0;
    s.ParentStream = -1;
    s.IntKeyOn = 0;
    s.AllowKON = 0;
    s.Error = 0;
    s.PlayOffset = 0;
    s.IOPBufferHalfSize = s.AllocHalfSize;

    const int FileIndex = GetFileID(FileID);
    if (FileIndex < 0 || OpenADPCMFile(S, FileIndex, 0) != 0) {
        s.Status = 0;
        return -1;
    }
    if (s.ResidentFlag == TO_VOICE) {
        SPU_KeyStatus[SPUChannel] = 2;
        SOUND_PauseStreamCheck[SPUChannel] = 0;
    }
    s.VAGPitch = 1;
    s.LoadSource = (s8)EXTERNAL_CDLOAD;
    s.Ch2Flag = 0;
    s.Status = 1;
    return S;
}

int StartStream(int Stream, int SPUChannel, int FileID, int LoopInfo, int AR)
{
    STREAMDATA &s = StreamBuffer[Stream];
    if (s.ResidentFlag == TO_SPU) s.SPUAddress = StreamMemoryEnd;
    else if (s.ResidentFlag == TO_VOICE && s.ParentChildFlag != 2) s.SPUAddress = s.AllocSPUAddress;

    const u32 IOPAddress = s.ResidentFlag == TO_IOP ? StreamIOPAddress : s.IOPAddress;
    if (IOPAddress == 0) {
        s.Status = 0;
        return -1;
    }
    s.IOPBufferSize = s.AllocSize;
    s.FileID = (u16)FileID;
    const int FileIndex = GetFileID(FileID);
    if (FileIndex < 0) {
        s.Status = 0;
        return -1;
    }
    s.AR = AR;
    s.PlayingHalf = 0;
    s.VolL = SPU_VolL[SPUChannel];
    s.VolR = SPU_VolR[SPUChannel];
    s.TranSize = 0;
    s.IOPCurrentAddress = IOPAddress;
    s.SPUChannel = (u8)SPUChannel;
    s.IOPCurrentRemainder = s.AllocSize;
    s.LoopInfo = (u8)LoopInfo;
    s.core0 = 0;
    s.core1 = 0;
    s.SPUCurrent = 0;
    if (OpenADPCMFile(Stream, FileIndex, 2) != 0) {
        s.Status = 0;
        return -1;
    }
    s.FileSeek = s.FileStart = s.TempSeek;
    s.FilePlaySize = s.FileRemainder = s.TempPlaySize;
    s.FileSize = s.TempFileSize;
    s.FileRemainder -= s.PlayOffset;
    s.FileSeek += s.PlayOffset;
    if (s.PlayOffset > s.FilePlaySize) {
        SOUND_StopStream(Stream, 0);
        return -1;
    }
    begin_file(s, FileID);

    int b = 0;
    if (s.ResidentFlag == TO_VOICE) b = SOUND_CheckSPUMemory(s.SPUAddress, s.IOPBufferHalfSize * 2);
    else if (s.ResidentFlag == TO_SPU) b = SOUND_CheckSPUMemory(s.SPUAddress, s.FilePlaySize);
    if (b == -1) {
        s.Status = 0;
        return -1;
    }
    return Stream;
}

void SOUND_AppendStream(int i, int FileID)
{
    STREAMDATA &s = StreamBuffer[i];
    if (s.Status != 1) return;
    const int FileIndex = GetFileID(FileID);
    if (FileIndex >= 0) OpenADPCMFile(i, FileIndex, 0);
    if (FileIndex < 0 || OpenADPCMFile(i, FileIndex, 2) != 0) {
        s.Status = 0;
        return;
    }
    s.FileID = (u16)FileID;
    s.FileSeek = s.FileStart = s.TempSeek;
    s.FilePlaySize = s.FileRemainder = s.TempPlaySize;
    s.FileSize = s.TempFileSize;
    begin_file(s, FileID);
}

void SOUND_SetStreamStartPosition(int i, u32 offset)
{
    STREAMDATA &s = StreamBuffer[i];
    if (s.Status != 1 || s.ParentChildFlag == 2) return;
    s.PlayOffset = s.ResidentFlag == TO_VOICE ? offset & ~15u : offset;
}

// ---- reading ----
// A piece of a file into the driver's memory. The game reads the files itself (LoadSource 1): the piece is there already, put by
// sound_driver_data, and what is left is to count it in.
void _CdStreamInt()
{
    if (cd_stage != 0) CD_EVENT_OCCURED = g_wake = true;
}

bool sceCdRead(u32 lsn, u32 sectors, u8 *to, bool fits)
{
    const bool ok = fits && disc_read(lsn, sectors, to);
    g_disc_done = g_disc_heard;
    return ok;
}

void _CdStreamStart(int startsec, int readptr, int writeptr, int filelen, int size, int i, cdFunc endfunc)
{
    if (cd_stage != 0) return;
    STREAMDATA &s = StreamBuffer[i];
    cd_stream = i;
    cd_startsec = startsec;
    cd_readptr = readptr;
    cd_writeptr = writeptr;
    cd_filelen = filelen;
    cd_datalen = size;
    cd_jdatalen = size;
    cd_readlen = 0;
    cd_stage = 1;
    cd_localcopy = false;
    cd_localstart = 0;
    cd_func = endfunc;
    cd_source = s.Source;
    s.LastLoadAddress = cd_writeptr;
    CD_IDLE = false;
    if (s.LoadSource != 1 && cd_source != 0) {
        g_disc_done = g_disc_heard;             // the disc finds the place at once
        return;
    }
    if (s.LoadSource != 1) s.SectorStart = cd_startsec = -1;    // a file of host0:, which is not there
    CD_EVENT_OCCURED = true;
}

// the end of a file of several tracks: where the last blocks that are not empty lie
void SOUND_FindEndOfData(int i)
{
    int c = 0;
    for (u32 at = cd_writeptr - 16; at < MEM_SIZE && (mem32(at) == 0 || mem32(at) == 0x77770007); at -= 16) c++;
    for (int a = 0; a < UserMaxStreams; a++) {
        STREAMDATA &t = StreamBuffer[a];
        if (t.ParentStream != i) continue;
        t.MIBEnd = StreamBuffer[i].LoopInfo == 0 ? 1 : 2;
        t.MIBLoop = StreamBuffer[i].IntTransSize - (16 + c * 16);
        t.MIBAddress = StreamBuffer[i].LastLoadAddress;
    }
}

void SOUND_CopyValues(int i, int dir);
void CDError_PauseStreams();
void CDError_ResumeStreams();

// one step of the reading: a run of whole sectors, or a part of one
void SOUND_HandleCDEvent()
{
    if (!CD_EVENT_OCCURED) return;
    CD_EVENT_OCCURED = false;
    if (cd_stage != 0) {
        STREAMDATA &s = StreamBuffer[cd_stream];
        cd_stage = 2;
        if (cd_localcopy && mem_holds(cd_writeptr, cd_readlen)) memcpy(g_mem + cd_writeptr, cd_buffer + cd_localstart, cd_readlen);
        const int last_readptr = cd_readptr, last_datalen = cd_datalen, last_writeptr = cd_writeptr;
        cd_readptr += cd_readlen;
        cd_datalen -= cd_readlen;
        cd_writeptr += cd_readlen;
        s.FileRemainder -= cd_readlen;
        s.FileSeek += cd_readlen;
        if (cd_datalen == 0) {
            if (s.ResidentFlag == TO_VOICE) {
                mem8(cd_writeptr - 15) = mem8(cd_writeptr - 31) = 0;
                if ((s.FileRemainder == 0 || cd_readptr == cd_filelen) && s.ParentStream != -1) SOUND_FindEndOfData(s.ParentStream);
            }
            cd_stage = 0;
        } else {
            if (s.FileRemainder == 0 || cd_readptr == cd_filelen) {     // the next file of the chain
                bool cont = false;
                const int a = ++s.ChainPos;
                int b = a < 9 ? s.ChainList[a] : 0;
                if ((s.LoopInfo == 0 || s.ChainCount >= a) && s.ResidentFlag == TO_VOICE) mem8(cd_writeptr - 15) = mem8(cd_writeptr - 31) = 0;
                if (s.ChainCount < a) {
                    s.ChainPos = 0;
                    if (a != 1) {
                        b = s.ChainList[0];
                    } else {
                        cd_filelen = s.FileSize;
                        s.FileRemainder = s.FilePlaySize;
                        s.FileSeek = s.FileStart;
                        cont = true;
                    }
                }
                if (!cont) {
                    OpenADPCMFile(cd_stream, GetFileID(b), 1);
                    s.FileID = (u16)b;
                    s.FileSeek = s.ChainFileSeek[s.ChainPos];
                    s.FileRemainder = s.ChainPlaySize[s.ChainPos];
                    s.FileSize = s.ChainFileSize[s.ChainPos];
                    cd_filelen = s.FileSize;
                    cd_source = s.Source;
                    if (cd_source == 0 && s.LoadSource != 1) s.SectorStart = -1;
                    cd_startsec = s.SectorStart;
                }
                cd_readptr = s.FileSeek;
            }
            const int start = cd_readptr;
            int end = cd_readptr + cd_datalen;
            bool local = false;
            if (cd_readptr + s.FileRemainder < (u32)end) end = cd_readptr + s.FileRemainder;
            if (cd_readptr % 2048 == 0) {
                if (end > cd_filelen) end = cd_filelen;
                if (end % 2048 != 0) {
                    if (end - start > 2048) end -= end % 2048;
                    else local = true;
                }
            } else {
                local = true;
                if ((start / 2048 + 1) * 2048 < end) end = (start / 2048 + 1) * 2048;
                if (end > cd_filelen) end = cd_filelen;
            }
            cd_readlen = end - start;
            bool result = true;
            cd_localcopy = local && s.LoadSource != 1;
            if (s.LoadSource == 1 || cd_source == 0) {
                if (cd_localcopy) cd_localstart = start % 2048;
                _CdStreamInt();
            } else if (local) {
                cd_localstart = start % 2048;
                result = sceCdRead(start / 2048 + cd_startsec, 1, cd_buffer, true);
            } else {
                const int sectors = (end - start) / 2048;
                result = sceCdRead(start / 2048 + cd_startsec, sectors, g_mem + (cd_writeptr & (MEM_SIZE - 1)), mem_holds(cd_writeptr, sectors * 2048));
            }
            if (!result) {
                if (E_CDErrorCheck == 0) {
                    CDError_PauseStreams();
                    E_CDErrorCheck = I_CDErrorCheck = CDCheck = 1;
                }
                cd_readptr = last_readptr;
                cd_datalen = last_datalen;
                cd_writeptr = last_writeptr;
                cd_stage = 0;
                CD_IDLE = true;
                return;
            }
        }
    }
    if (cd_stage == 0) {
        if (E_CDErrorCheck == 0 && I_CDErrorCheck == 1 && CD_ERR_Stream == cd_stream) {
            I_CDErrorCheck = 0;
            CDError_ResumeStreams();
        }
        CD_IDLE = true;
        if (cd_func) cd_func();
    }
}

u32 SOUND_GetFileLSN(int i) { return file_at(GetFileID(i)).lsn; }

// the request, for the game
void SOUND_CopyEXTERNALData(int i)
{
    const STREAMDATA &s = StreamBuffer[i];
    EXT_LD_CNTR = (EXT_LD_CNTR + 1) & 0x3f;
    EXT_LD_IOP_ADDR = s.IOPCurrentAddress;
    EXT_LD_CHAIN_COUNT = s.ChainCount;
    EXT_LD_CHAIN_POS = s.ChainPos;
    EXT_LD_REMAIN = s.FileRemainder;
    EXT_LD_OFFSET = s.FileSeek;
    for (int a = 0; a <= s.ChainCount; a++) {
        EXT_LD_SEEK[a] = s.ChainFileSeek[a];
        EXT_LD_ID[a] = s.ChainList[a];
        EXT_LD_PLAYSIZE[a] = s.ChainPlaySize[a];
        EXT_LD_LSN[a] = a == 0 ? s.SectorStart : SOUND_GetFileLSN(s.ChainList[a]);
    }
}

void cdend_StreamFullBuffer() { endfunc_load(); }

void cdend_StreamOnceOff()
{
    STREAMDATA &s = StreamBuffer[cd_stream];
    if (s.ResidentFlag == TO_VOICE && s.LoopInfo != 1) return;
    s.LoopInfo = 2;
    endfunc_load();
}

// The next `Size` bytes of a stream's file: asks the game for them (EXTERNAL_CDLOAD_FLAG false), or takes them in.
void LoadDataFromDisk(int i, int Size, cdFunc endfunc)
{
    STREAMDATA &s = StreamBuffer[i];
    if (!EXTERNAL_CDLOAD_FLAG) {
        SOUND_CopyEXTERNALData(i);
        EXT_LD_DEST = s.ResidentFlag == TO_EE ? TO_EE : TO_IOP;
    }
    if (s.LoopInfo == 2) {
        s.PlayingHalf = 3;
        StreamBusy = 0;
        if (s.ResidentFlag != TO_VOICE) {
            cd_stream = i;
            if (endfunc) endfunc();
        }
        return;
    }
    int remain = s.FileRemainder;
    if (s.LoadSource == 1 && EXTERNAL_CDLOAD_FLAG) remain = s.LastTranSize;
    else
        for (int a = s.ChainPos; a < s.ChainCount; a++) remain += s.ChainPlaySize[a + 1];
    s.LastTranSize = remain;
    s.LastBufferSize = Size;
    if (endfunc) endfunc_load = endfunc;

    const bool full = remain > Size || s.LoopInfo == 0;
    if (!full && s.LoopInfo != 1 && s.ResidentFlag == TO_VOICE) return;
    if (!full) Size = remain;
    if (!EXTERNAL_CDLOAD_FLAG) EXT_LD_SIZE = Size;
    else _CdStreamStart(s.SectorStart, s.FileSeek, s.IOPCurrentAddress, s.FileSize, Size, i, full ? cdend_StreamFullBuffer : cdend_StreamOnceOff);
}

// ---- from the driver's memory to the chip's ----
// A file with a header (VAGp, MSVp): it is 48 bytes, and has the pitch.
u32 CheckVAGHeader(int i, u32 IOPAddr)
{
    STREAMDATA &s = StreamBuffer[i];
    const u32 name = mem32(IOPAddr);
    if (name != 0x70474156 && name != 0x7056534d) return 0;
    if (s.VAGPitch == 1) {
        const u32 raw = mem32(IOPAddr + 16) >> 8, rate = (raw & 0xff00) | (raw & 0xff0000) >> 16, Pitch = rate * 4096 / 48000;
        if (!s.KeyOffFlag) {
            if (!SOUND_PauseStreamCheck[s.SPUChannel]) s.Pitch = (s16)Pitch;
            SPU_PausePitch[s.SPUChannel] = (u16)Pitch;
            if (s.Ch2Flag == 1) SPU_PausePitch[s.SPUChannel2] = (u16)Pitch;
        }
    }
    s.FilePlaySize -= 48;
    s.FileStart += 48;
    s.ChainFileSeek[0] += 48;
    s.ChainPlaySize[0] -= 48;
    return 48;
}

void SOUND_HandleSPUTransfer(int i, u32 IOPAddr, u32 SPUAddr, u32 Size)
{
    if (mem_holds(IOPAddr, Size)) spu2_write(SPUAddr, g_mem + IOPAddr, Size);
    g_spu_done = g_spu_heard;
    StreamBuffer[i].TranSize += Size;
}

// Bytes 1 of the 16-byte blocks of sound are the voice's marks: 6 a loop begins, 3 it ends and goes round, 1 the end, 7 the end and silence.
u32 SOUND_CheckLoopingMIB(int i)
{
    STREAMDATA &s = StreamBuffer[i];
    if (s.MIBEnd != 1 || s.IOPCurrentAddress != s.MIBAddress) return 0;
    s.MIBEnd = 0;
    return s.MIBLoop;
}

// the next half of a stream's buffer
void SOUND_StreamTransferToSPU(int i, u32 Size, u32 BufferHalf)
{
    STREAMDATA &s = StreamBuffer[i];
    u32 TranIOPAddr = s.IOPCurrentAddress, TranSize = Size, TranSPUAddr = s.SPUAddress + BufferHalf * s.AllocHalfSize;
    if (s.ParentChildFlag) {
        TranIOPAddr += s.IntTransOffset;
        TranSize = s.IntTransSize;
        TranSPUAddr = s.SPUAddress + BufferHalf * TranSize;
    }
    if (BufferHalf <= 1) {
        const u32 at = s.IOPCurrentAddress + s.IntTransOffset;
        mem8(at + 1) = 6;
        if (const u32 end = SOUND_CheckLoopingMIB(i)) TranSize = end;
        mem8(at + TranSize - 15) = 3;
    }
    SOUND_HandleSPUTransfer(i, TranIOPAddr, TranSPUAddr, TranSize);
}

// a stream's first piece
void SOUND_StreamPreLoading(int i, u32 Size)
{
    STREAMDATA &s = StreamBuffer[i];
    if (s.LoopInfo == 2) return;
    u32 TranIOPAddr = s.IOPCurrentAddress, TranSize;
    if (s.ParentChildFlag) {
        TranSize = s.IntTransSize;
        TranIOPAddr += s.IntTransOffset;
        mem8(s.IOPAddress + s.IntTransOffset + 1) = 6;
    } else {
        const u32 offset = CheckVAGHeader(i, TranIOPAddr);
        TranIOPAddr += offset;
        if (s.LastTranSize - offset < Size) {
            TranSize = s.LastTranSize - offset;
            s.PlayingHalf = 2;
        } else {
            TranSize = Size - offset;
        }
        mem8(s.IOPAddress + offset + 1) = 6;
        mem8(s.IOPAddress + TranSize - 15) = 3;
    }
    SOUND_HandleSPUTransfer(i, TranIOPAddr, s.SPUAddress, TranSize);
}

// The last piece of a file. flag: 0 a stream on its own; of several tracks 1 the first half, 2 the half `BufferHalf`, 3 all there is
void SOUND_StreamReadyToDie(int i, u32 BufferHalf, u32 Size, int flag)
{
    STREAMDATA &s = StreamBuffer[i];
    cd_stream = i;
    if (s.PlayingHalf == 3) {
        SPU_DMA_TRANS_FLAG = false;
        return;
    }
    if (s.ResidentFlag == TO_SPU) {
        const u32 offset = CheckVAGHeader(i, s.IOPCurrentAddress);
        SOUND_HandleSPUTransfer(i, s.IOPCurrentAddress + offset, s.SPUAddress, cd_jdatalen - offset);
        return;
    }
    if (s.ResidentFlag != TO_VOICE) {
        if (s.ResidentFlag == TO_EE) {
            if (s.LoadSource == 0) {
                if (mem_holds(s.IOPCurrentAddress, s.LastTranSize)) SOUND_TransferDataToEE(g_mem + s.IOPCurrentAddress, s.SPUAddress, s.LastTranSize);
                EE_LastTranSize = s.LastTranSize;
                EE_TranCount++;
            }
            s.SPUCurrent = Size;
            s.SPUChannel = 2;
        }
        SPU_DMA_TRANS_FLAG = false;
        return;
    }
    u32 TranIOPAddr = s.IOPCurrentAddress, TranSize, TranSPUAddr = s.SPUAddress, offset = 0;
    if (flag == 0) {
        TranSize = s.LastTranSize;
        offset = CheckVAGHeader(i, TranIOPAddr);
        TranSPUAddr += BufferHalf * s.AllocHalfSize;
    } else {
        TranSize = s.IntTransSize;
        TranIOPAddr += s.IntTransOffset;
        if (flag == 2) TranSPUAddr += TranSize * BufferHalf;
    }
    if (flag != 1) {
        const u32 last = s.MIBEnd == 2 ? TranIOPAddr + s.MIBLoop : TranIOPAddr + TranSize - 32;
        mem8(last + 1) = 1;
        mem8(last + 17) = 7;
    }
    SOUND_HandleSPUTransfer(i, TranIOPAddr + offset, TranSPUAddr, TranSize - offset);
}

void SOUND_UpdateParentChild(int i)
{
    STREAMDATA &s = StreamBuffer[i];
    if (s.iStatus == 5) return;
    if (s.ParentChildFlag == 1) s.TransCounter++;
    else if (s.ParentChildFlag == 2) s.TransCounter = StreamBuffer[s.ParentStream].TransCounter;
}

// the stream that reads a file of several tracks has come to its end: so have the others
void end_with_parent(const STREAMDATA &s)
{
    if (s.ParentChildFlag != 1) return;
    for (int a = 0; a < UserMaxStreams; a++)
        if (StreamBuffer[a].ParentStream == s.ParentStream) StreamBuffer[a].LoopInfo = s.LoopInfo;
}

// A piece that is there goes to the chip, and the next one is read. BufferHalf: 0 and 1 the half it goes to, 2 a stream's first piece, 4 the second half
// of the first piece of a file of several tracks.
void UpdateStream(int i, int Size, int BufferHalf, cdFunc endfunc)
{
    STREAMDATA &s = StreamBuffer[i];
    const bool first = BufferHalf == 2 || BufferHalf == 4;
    SPU_DMA_TRANS_FLAG = true;
    SOUND_UpdateParentChild(i);
    if (s.LoopInfo == 2) {
        if (!s.ParentChildFlag) {
            SOUND_StreamReadyToDie(i, first ? 0 : BufferHalf, Size, 0);
        } else if (!first) {
            SOUND_StreamReadyToDie(i, BufferHalf, Size, 2);
            end_with_parent(s);
        } else {
            const STREAMDATA &parent = StreamBuffer[s.ParentStream];
            end_with_parent(s);
            if (BufferHalf == 4) {
                SPU_DMA_TRANS_FLAG = false;
            } else if (parent.LastTranSize < parent.AllocSize) {
                SOUND_StreamReadyToDie(i, 0, Size, 3);
            } else {
                SOUND_StreamReadyToDie(i, 0, s.IntTransSize, 1);
                deliver();
                SPU_DMA_TRANS_FLAG = true;
                s.IOPCurrentAddress += parent.AllocHalfSize;
                SOUND_StreamReadyToDie(i, 1, s.IntTransSize, 2);
            }
        }
        s.PlayingHalf = 3;
        StreamBusy = 0;
        endfunc();
        return;
    }
    if (s.ResidentFlag == TO_SPU) {
        const u32 offset = CheckVAGHeader(i, s.IOPCurrentAddress);
        Size -= offset;
        SOUND_HandleSPUTransfer(i, s.IOPCurrentAddress + offset, s.SPUAddress, Size);
        s.SPUAddress += Size;
        deliver();
    } else if (s.ResidentFlag != TO_VOICE) {
        if (s.ResidentFlag == TO_EE) {
            if (!s.LoadSource) {
                if (mem_holds(s.IOPCurrentAddress, Size)) SOUND_TransferDataToEE(g_mem + s.IOPCurrentAddress, s.SPUAddress, Size);
                EE_LastTranSize = Size;
                EE_TranCount++;
            }
            s.SPUCurrent = Size;
            s.SPUChannel = (s.SPUChannel + 1) & 1;
            s.SPUAddress += Size;
        }
        SPU_DMA_TRANS_FLAG = false;
    } else if (BufferHalf == 2) {
        SOUND_StreamPreLoading(i, Size);
    } else if (BufferHalf == 4) {
        mem8(s.IOPAddress + s.IntTransOffset + Size / 2 + s.IntTransSize - 15) = 3;
        SOUND_HandleSPUTransfer(i, s.IOPCurrentAddress + s.IntTransOffset + Size / 2, s.SPUAddress + s.IntTransSize, s.IntTransSize);
    } else {
        SOUND_StreamTransferToSPU(i, Size, BufferHalf);
    }
    if (s.ParentChildFlag == 2) s.LoopInfo = StreamBuffer[s.ParentStream].LoopInfo;
    if (s.ParentChildFlag && BufferHalf == 2) {
        endfunc();
        return;
    }
    s.IOPCurrentAddress += Size;
    s.IOPCurrentRemainder -= Size;
    if (s.ResidentFlag != TO_IOP && s.IOPCurrentRemainder == 0) {
        s.IOPCurrentRemainder = s.AllocSize;
        s.IOPCurrentAddress = s.IOPAddress;
    }
    if (first || s.ParentChildFlag == 2) {
        endfunc();
        return;
    }
    if (E_CDErrorCheck == 1) return;
    LoadDataFromDisk(i, s.ResidentFlag != TO_VOICE ? s.AllocSize : s.AllocHalfSize, endfunc);
}

// ---- what follows a piece ----
void cdend_PreloadedDataNowInSPU()
{
    if (StreamBuffer[cd_stream].iStatus == 5) StreamBuffer[cd_stream].iStatus = 1;
    StreamBusy = 0;
}

void cdend_IntPreloadedDataNowInSPU()
{
    if (StreamBuffer[cd_stream].iStatus == 6) StreamBuffer[cd_stream].iStatus = 1;
    StreamBusy = 0;
}

void cdend_InterleavedSecondTransfer()
{
    if (StreamBuffer[cd_stream].iStatus == 5) StreamBuffer[cd_stream].iStatus = 6;
    StreamBusy = 0;
}

void cdend_PreloadDataNowInIOP()
{
    const STREAMDATA &s = StreamBuffer[cd_stream];
    if (s.iStatus == 5) UpdateStream(cd_stream, s.AllocSize, 2, s.ParentChildFlag == 0 ? cdend_PreloadedDataNowInSPU : cdend_InterleavedSecondTransfer);
    else StreamBusy = 0;
}

void cdend_KeyedOn()
{
    if (StreamBuffer[cd_stream].iStatus == 7) StreamBuffer[cd_stream].iStatus = 0;
    StreamBusy = 0;
    IOPRequestLoad = -1;
}

void cdend_FirstHalfPlayed()
{
    if (StreamBuffer[cd_stream].PlayingHalf != 3) StreamBuffer[cd_stream].PlayingHalf = 1;
    StreamBusy = 0;
}

void cdend_SecondHalfPlayed()
{
    if (StreamBuffer[cd_stream].PlayingHalf != 3) StreamBuffer[cd_stream].PlayingHalf = 0;
    StreamBusy = 0;
}

// ---- a stream begins to sound ----
int SOUND_PerformKeyOn(int i)
{
    STREAMDATA &s = StreamBuffer[i];
    if (s.ParentStream != -1) {
        STREAMDATA &parent = StreamBuffer[s.ParentStream];
        if (parent.IntKeyOn == 1) return 0;
        u32 cores[2] = {};
        for (int a = 0; a < UserMaxStreams; a++) {
            const STREAMDATA &t = StreamBuffer[a];
            if (t.ParentStream != s.ParentStream) continue;
            if (t.TransCounter != s.TransCounter || s.TransCounter == 0) return -1;     // not all of the tracks are there yet
            cores[SOUND_GetCore(t.SPUChannel)] |= voice_bit(t.SPUChannel);
            if (t.Ch2Flag) cores[SOUND_GetCore(t.SPUChannel2)] |= voice_bit(t.SPUChannel2);
        }
        parent.IntKeyOn = 1;
        parent.core0 = cores[0];
        parent.core1 = cores[1];
        const bool paused = SOUND_PauseStreamCheck[s.SPUChannel] != 0;
        for (int a = 0; a < UserMaxStreams; a++) {
            const STREAMDATA &t = StreamBuffer[a];
            if (t.ParentStream != s.ParentStream) continue;
            const u16 c = SPU_PausePitch[s.SPUChannel];
            if (parent.AllowKON == 1) {
                SetVoiceData(t.SPUChannel, t.Pitch, 0, 0, 0x5000, 0);
                if (t.Ch2Flag) SetVoiceData(t.SPUChannel2, t.Pitch, 0, 0, 0x5000, 0);
            } else if (s.KeyOffFlag == 0) {
                SetVoiceData(t.SPUChannel, s.Pitch, t.VolL, t.VolR, t.SPUAddress, t.AR);
                SPU_KeyStatus[t.SPUChannel] = 3;
                if (t.Ch2Flag) {
                    SetVoiceData(t.SPUChannel2, s.Pitch, t.VolL2, t.VolR2, t.SPUAddress, t.AR);
                    SPU_KeyStatus[t.SPUChannel2] = 3;
                }
            } else {
                sceSdSetAddr(voice_of(s.SPUChannel) | SD_VA_LSAX, t.SPUAddress);
                // the second voice's core with the first one's number, as the PS2's
                if (s.Ch2Flag) sceSdSetAddr((u16)SD_VOICE(SOUND_GetCore(s.SPUChannel2), SOUND_GetSPUChannel(s.SPUChannel)) | SD_VA_LSAX, t.SPUAddress);
            }
            if (paused) {
                SPU_PausePitch[t.SPUChannel] = c;
                if (t.Ch2Flag) SPU_PausePitch[t.SPUChannel2] = c;
            }
        }
        if (s.KeyOffFlag == 0) {
            for (int core = 0; core < 2; core++)
                if (cores[core]) key_on(core, cores[core]);
            SOUND_DelayKeyOnOff();
        }
        return 0;
    }

    s.IntKeyOn = 1;
    const int core = SOUND_GetCore(s.SPUChannel), core2 = s.Ch2Flag ? SOUND_GetCore(s.SPUChannel2) : core;
    const u32 second = s.Ch2Flag ? voice_bit(s.SPUChannel2) : 0, skon = voice_bit(s.SPUChannel) | (core2 == core ? second : 0);
    if (s.AllowKON == 1) {
        SetVoiceData(s.SPUChannel, 0x400, 0, 0, 0x5000, 0);
        if (s.Ch2Flag) SetVoiceData(s.SPUChannel2, 0x400, 0, 0, 0x5000, 0);
        key_on(core, skon);
        if (core2 != core) key_on(core2, second);
        SOUND_DelayKeyOnOff();
        return 0;
    }
    const u16 c = SPU_PausePitch[s.SPUChannel];
    if (s.KeyOffFlag == 0) {
        SetVoiceData(s.SPUChannel, s.Pitch, s.VolL, s.VolR, s.SPUAddress, s.AR);
        if (s.Ch2Flag) {
            SetVoiceData(s.SPUChannel2, s.Pitch, s.VolL2, s.VolR2, s.SPUAddress, s.AR);
            SPU_KeyStatus[s.SPUChannel2] = 3;
        }
        key_on(core, skon);
        if (core2 != core) key_on(core2, second);
        SPU_KeyStatus[s.SPUChannel] = 3;
        SOUND_DelayKeyOnOff();
    } else {
        sceSdSetAddr(voice_of(s.SPUChannel) | SD_VA_LSAX, s.SPUAddress);
        if (s.Ch2Flag) sceSdSetAddr(voice_of(s.SPUChannel2) | SD_VA_LSAX, s.SPUAddress);
    }
    if (SOUND_PauseStreamCheck[s.SPUChannel]) SPU_PausePitch[s.SPUChannel] = c;
    return 0;
}

void SOUND_StreamDisableKeyOn(int i)
{
    if (SOUND_CheckStream(i) != 0) return;
    const STREAMDATA &s = StreamBuffer[i];
    if (s.Status == 0 || s.iStatus != 2) return;
    StreamBuffer[s.ParentStream != -1 ? s.ParentStream : i].AllowKON = 1;
}

// the pitch a pause has put away, back to the stream
void end_hold(STREAMDATA &t, bool second)
{
    if (SOUND_PauseStreamCheck[t.SPUChannel] != 1) return;
    t.Pitch = (s16)SPU_PausePitch[t.SPUChannel];
    SOUND_PauseStreamCheck[t.SPUChannel] = 0;
    if (second) {
        t.Pitch = (s16)SPU_PausePitch[t.SPUChannel2];
        SOUND_PauseStreamCheck[t.SPUChannel2] = 0;
    }
}

void SOUND_StreamAllowKeyOn(int i)
{
    STREAMDATA &s = StreamBuffer[i];
    if (s.ParentStream != -1) {
        STREAMDATA &parent = StreamBuffer[s.ParentStream];
        if (parent.AllowKON == 0) return;
        parent.AllowKON = 0;
        if (parent.IntKeyOn != 1) return;
        for (int a = 0; a < UserMaxStreams; a++) {
            STREAMDATA &t = StreamBuffer[a];
            if (t.ParentStream != s.ParentStream) continue;
            end_hold(t, s.Ch2Flag != 0);
            SetVoiceData(t.SPUChannel, t.Pitch, t.VolL, t.VolR, t.SPUAddress, t.AR);
            SPU_KeyStatus[t.SPUChannel] = 3;
            if (s.Ch2Flag) {        // the asked stream's flag for all of them, as the PS2's
                SetVoiceData(t.SPUChannel2, t.Pitch, t.VolL2, t.VolR2, t.SPUAddress, t.AR);
                SPU_KeyStatus[t.SPUChannel2] = 3;
            }
        }
        if (parent.KeyOffFlag == 0) {
            const u32 core0 = parent.core0, core1 = parent.core1;
            if (core0) key_on(0, core0);
            if (core1) key_on(1, core1);
            SOUND_DelayKeyOnOff();
        }
        return;
    }
    if (s.AllowKON == 0) return;
    s.AllowKON = 0;
    if (s.IntKeyOn == 0) return;
    end_hold(s, s.Ch2Flag != 0);
    SetVoiceData(s.SPUChannel, s.Pitch, s.VolL, s.VolR, s.SPUAddress, s.AR);
    const int core = SOUND_GetCore(s.SPUChannel);
    u32 ch = voice_bit(s.SPUChannel);
    if (s.Ch2Flag) {
        SetVoiceData(s.SPUChannel2, s.Pitch, s.VolL2, s.VolR2, s.SPUAddress, s.AR);
        const int core2 = SOUND_GetCore(s.SPUChannel2);
        if (core2 == core) ch |= voice_bit(s.SPUChannel2);
        else key_on(core2, voice_bit(s.SPUChannel2));
        SPU_KeyStatus[s.SPUChannel2] = 3;
    }
    key_on(core, ch);
    SPU_KeyStatus[s.SPUChannel] = 3;
    SOUND_DelayKeyOnOff();
}

void SOUND_StreamAddSPUChannel(int StrmChan, int SPUChan, int VolL, int VolR)
{
    STREAMDATA &s = StreamBuffer[StrmChan];
    if (s.Status != 1) return;
    SOUND_StopStream(SPUChan + 64, 0);
    s.SPUChannel2 = (u16)SPUChan;
    s.VolL2 = (u16)VolL;
    s.VolR2 = (u16)VolR;
    s.Ch2Flag = 1;
    SPU_KeyStatus[SPUChan] = 2;
    if (s.KeyOffFlag == 0) SPU_PausePitch[SPUChan] = (u16)s.Pitch;
}

// ---- several channels from one file ----
void SOUND_SetStreamParent_Int(int S, int Track, u32 TrackSize)
{
    if (SOUND_CheckStream(S) != 0) return;
    STREAMDATA &s = StreamBuffer[S];
    if (s.MemoryAllocated == 0 || s.Status == 0 || s.ParentChildFlag == 2 || s.ResidentFlag != TO_VOICE || s.IntKeyOn) return;
    s.ParentStream = S;
    s.ParentChildFlag = 1;
    s.IntTransOffset = Track * TrackSize;
    s.IntTransSize = TrackSize;
    s.IOPBufferHalfSize = TrackSize;
}

void SOUND_SetStreamChild_Int(int CP, int SPUChan, int Track, int VolL, int VolR, u32 SPUAddr)
{
    const int Child = CP >> 8, Parent = CP & 0xff;
    if (SOUND_CheckStream(Child) != 0 || SOUND_CheckStream(Parent) != 0) return;
    STREAMDATA &c = StreamBuffer[Child];
    const STREAMDATA &p = StreamBuffer[Parent];
    if (p.Status == 0 || p.ParentChildFlag != 1 || p.IntKeyOn != 0) return;
    SOUND_StopStream(Child, 0);
    c.USR_LInfo = p.USR_LInfo;
    c.USR_StrID = p.USR_StrID;
    c.IOPAddress = p.IOPAddress;
    c.USR_AR = p.USR_AR;
    c.USR_SPUChannel = SPUChan;
    SPU_VolL[SPUChan] = (s16)VolL;
    SPU_VolR[SPUChan] = (s16)VolR;
    if (SPUAddr == 0) {
        if (c.IOPAddress == 0) return;
        c.SPUAddress = c.AllocSPUAddress;
    } else {
        c.AllocSize = p.AllocSize;
        c.AllocHalfSize = p.AllocHalfSize;
        c.SPUAddress = SPUAddr;
    }
    c.Pitch = p.Pitch;
    SPU_PausePitch[SPUChan] = (u16)p.Pitch;
    c.iStatus = 2;
    c.ResidentFlag = TO_VOICE;
    c.ParentChildFlag = 2;
    c.TransCounter = 0;
    c.ParentStream = Parent;
    c.IntTransOffset = Track * p.IntTransSize;
    c.IntTransSize = p.IntTransSize;
    c.IOPBufferHalfSize = p.IntTransSize;
    SPU_KeyStatus[SPUChan] = 2;
    SOUND_PauseStreamCheck[SPUChan] = 0;
    c.Status = 1;
}

void SOUND_SetStreamTrack_Int(int i, int track)
{
    if (SOUND_CheckStream(i) != 0 || StreamBuffer[i].ParentStream == -1) return;
    StreamBuffer[i].IntTransOffset = track * StreamBuffer[StreamBuffer[i].ParentStream].IntTransSize;
}

// ---- the requests ----
void HandleEERequest(int i, bool child)
{
    STREAMDATA &s = StreamBuffer[i];
    if (child) cd_stream = i;
    if (s.Status != 1) return;
    StreamBusy = 1;
    const bool voice = s.ResidentFlag == TO_VOICE;
    switch (s.iStatus) {
    case 5:
        if (child) UpdateStream(cd_stream, StreamBuffer[s.ParentStream].AllocSize, 2, cdend_InterleavedSecondTransfer);
        else LoadDataFromDisk(i, s.AllocSize, cdend_PreloadDataNowInIOP);
        break;
    case 6:
        cd_stream = i;
        UpdateStream(i, s.AllocSize, 4, cdend_IntPreloadedDataNowInSPU);
        IOPRequestLoad = -1;
        break;
    case 1:
        if (!voice) {
            s.iStatus = 7;
            LoadDataFromDisk(i, s.AllocSize, cdend_KeyedOn);
            break;
        }
        if (SOUND_PerformKeyOn(i) == -1) {
            StreamBusy = 0;
            return;
        }
        SPU_KeyStatus[s.SPUChannel] = 1;
        if (s.PlayingHalf != 3 && s.PlayingHalf != 2) {
            s.iStatus = 7;
            if (child) cdend_KeyedOn();
            else LoadDataFromDisk(i, s.AllocHalfSize, cdend_KeyedOn);
        } else {
            s.iStatus = 0;
            StreamBusy = 0;
        }
        break;
    case 0:
        if (!voice) UpdateStream(i, s.AllocSize, 0, cdend_KeyedOn);
        else if (s.PlayingHalf == 0) UpdateStream(i, s.AllocHalfSize, 0, cdend_FirstHalfPlayed);
        else if (s.PlayingHalf == 1) UpdateStream(i, s.AllocHalfSize, 1, cdend_SecondHalfPlayed);
        break;
    }
}

// a stream wants its next piece
void SetIOPRequest(int stream)
{
    STREAMDATA &s = StreamBuffer[stream];
    if (s.ParentChildFlag == 2) {
        if (s.TransCounter != StreamBuffer[s.ParentStream].TransCounter || s.iStatus == 1 || s.iStatus == 6) HandleEERequest(stream, true);
        else if (s.iStatus == 5) s.iStatus = 2;
        return;
    }
    if (s.ParentChildFlag == 1) {
        for (int i = 0; i < UserMaxStreams; i++)
            if (StreamBuffer[i].ParentStream == s.ParentStream && StreamBuffer[i].TransCounter != s.TransCounter) return;
        if (s.iStatus == 6) {
            HandleEERequest(stream, true);
            return;
        }
    }
    IOPRequestLoad = stream;
    if (s.LoadSource == 1) {
        EXTERNAL_CDLOAD_FLAG = false;
        HandleEERequest(stream, false);
        if (s.PlayingHalf == 3) IOPRequestLoad = -1;
        EXTERNAL_CDLOAD_FLAG = true;
    } else {
        EXT_LD_DEST = 124;
    }
}

// Has the game brought a piece (command 9)? True: it has, and this pass begins no other stream's.
bool SOUND_CheckForEERequest()
{
    static int jh;
    const auto forget = [] {
        IOPRequestLoad = -1;
        LoadFromEE = 0xffff;
        StreamBusy = 0;
    };
    const bool brought = LoadFromEE != 0xffff && IOPRequestLoad == LoadFromEE;
    if (brought && (StreamBuffer[IOPRequestLoad].iStatus == 2 || StreamBuffer[IOPRequestLoad].Status == 0)) forget();

    if (IOPRequestLoad != -1 && StreamBuffer[IOPRequestLoad].ResidentFlag == TO_EE && LoadFromEE != IOPRequestLoad && ++jh >= 8) {
        jh = 0;
        if (StreamBuffer[IOPRequestLoad].iStatus == 5) StreamBuffer[IOPRequestLoad].iStatus = 2;
        forget();
        return false;
    }
    if (LoadFromEE == 0xffff || IOPRequestLoad != LoadFromEE) {
        if (StreamBusy == 2) StreamBusy = 0;
        return false;
    }
    const int i = LoadFromEE;
    if (StreamBuffer[i].LoadSource != 0 && LastLoadCheck != EXT_LD_CNTR) {      // a piece that was asked for before this one
        LoadFromEE = 0xffff;
        return false;
    }
    if (LoadEECounter == MyCounter) {
        jh = 0;
        IOPRequestLoad = -1;
        LoadFromEE = 0xffff;
        if (E_CDErrorCheck != 1) {
            if (StreamBuffer[i].LoadSource == 1) LoadDataFromDisk(i, EXT_LD_SIZE, nullptr);
            else HandleEERequest(i, false);
            MyCounter++;
        }
    }
    if (StreamBusy == 2) StreamBusy = 0;
    return true;
}

// ---- a fault of the disc ----
void SOUND_CopyValues(int i, int dir)
{
    if (dir == 0) {
        STREAMDATA &s = StreamBuffer[i];
        CD_ERR_Stream = (u8)i;
        CD_ERR_FileSeek = s.FileSeek;
        CD_ERR_SPUAddress = s.SPUAddress;
        CD_ERR_PlayingHalf = s.PlayingHalf;
        CD_ERR_iStatus = s.iStatus;
        CD_ERR_FileRemainder = s.FileRemainder;
        CD_ERR_ChainPos = s.ChainPos;
        CD_ERR_FileID = s.FileID;
        CD_ERR_FileSize = s.FileSize;
        CD_ERR_SectorStart = s.SectorStart;
        CD_ERR_IOPCurrentAddress = s.IOPCurrentAddress;
        CD_ERR_IOPCurrentRemainder = s.IOPCurrentRemainder;
        CD_ERR_TransCounter = s.TransCounter;
        s.Error = 1;
    } else {
        STREAMDATA &s = StreamBuffer[CD_ERR_Stream];
        s.FileSeek = CD_ERR_FileSeek;
        s.SPUAddress = CD_ERR_SPUAddress;
        s.PlayingHalf = CD_ERR_PlayingHalf;
        s.iStatus = CD_ERR_iStatus;
        s.FileRemainder = CD_ERR_FileRemainder;
        s.ChainPos = CD_ERR_ChainPos;
        s.FileID = CD_ERR_FileID;
        s.FileSize = CD_ERR_FileSize;
        s.SectorStart = CD_ERR_SectorStart;
        s.IOPCurrentAddress = CD_ERR_IOPCurrentAddress;
        s.IOPCurrentRemainder = CD_ERR_IOPCurrentRemainder;
        s.TransCounter = (u8)CD_ERR_TransCounter;
    }
}

void CDError_PauseStreams()
{
    for (int a = 0; a < UserMaxStreams; a++) {
        const STREAMDATA &s = StreamBuffer[a];
        const int SPUChan = s.SPUChannel;
        if (s.Status != 1 || s.ResidentFlag != TO_VOICE || SOUND_PauseStreamCheck[SPUChan] == 1) continue;
        const u16 pitch = (u16)s.Pitch;
        SPU_CDError[SPUChan] = 1;
        SOUND_PauseStreamCheck[SPUChan] = 0;
        if (s.Ch2Flag == 1) {
            SOUND_PauseStreamCheck[s.SPUChannel2] = 0;
            SOUND_SetChannelPitch(s.SPUChannel2, 0);
        }
        SOUND_SetChannelPitch(SPUChan, 0);
        if (s.Ch2Flag == 1) SPU_PausePitch[s.SPUChannel2] = pitch;
        SPU_PausePitch[SPUChan] = pitch;
    }
}

void CDError_ResumeStreams()
{
    // the tracks of one file go on from the same place
    for (int i = 0; i < UserMaxStreams; i++) {
        const STREAMDATA &s = StreamBuffer[i];
        if (s.ParentChildFlag != 1 || s.Status != 1) continue;
        const u32 SPUOffset = sceSdGetAddr(voice_of(s.SPUChannel) | SD_VA_NAX) - s.SPUAddress;
        for (int a = 0; a < UserMaxStreams; a++) {
            const STREAMDATA &t = StreamBuffer[a];
            if (t.ParentStream != s.ParentStream || t.Status != 1 || a == i) continue;
            sceSdSetAddr(voice_of(t.SPUChannel) | SD_VA_NAX, t.SPUAddress + SPUOffset);
            if (t.Ch2Flag == 1) sceSdSetAddr(voice_of(t.SPUChannel2) | SD_VA_NAX, t.SPUAddress + SPUOffset);
        }
    }
    for (int a = 0; a < UserMaxStreams; a++) {
        STREAMDATA &s = StreamBuffer[a];
        const int SPUChan = s.SPUChannel;
        if (s.Status != 1 || s.ResidentFlag != TO_VOICE || SPU_CDError[SPUChan] == 0) continue;
        if (s.Ch2Flag == 1) SOUND_SetChannelPitch(s.SPUChannel2, SPU_PausePitch[SPUChan]);
        SOUND_SetChannelPitch(SPUChan, SPU_PausePitch[SPUChan]);
        s.Pitch = (s16)SPU_PausePitch[SPUChan];
    }
    memset(SPU_CDError, 0, sizeof SPU_CDError);
}

void SOUND_RestartFromCDError()
{
    if (E_CDErrorCheck != 1) return;
    if (StreamBuffer[CD_ERR_Stream].Error == 1) SOUND_CopyValues(CD_ERR_Stream, 1);
    CD_IDLE = true;
    E_CDErrorCheck = 0;
    IOPRequestLoad = -1;
    StreamBusy = 0;
}

void SOUND_EXTERNAL_CDErrorPause()
{
    if (E_CDErrorCheck != 0) return;
    CDError_PauseStreams();
    E_CDErrorCheck = 1;
}

void SOUND_EXTERNAL_CDErrorRestart()
{
    if (E_CDErrorCheck == 0) return;
    CDError_ResumeStreams();
    E_CDErrorCheck = 0;
    StreamBusy = 0;
}

// ---- the pass ----
// Is there nothing to do for stream i in round a? Round 0: the voices that play; 1: those that begin too; 2: files that are not played.
bool SOUND_CheckUpdate(int i, int a)
{
    if (I_CDErrorCheck == 1) {
        if (StreamBuffer[CD_ERR_Stream].Status == 1 && StreamBuffer[CD_ERR_Stream].Error) return i != CD_ERR_Stream;
        I_CDErrorCheck = 0;
        CDError_ResumeStreams();
    }
    const STREAMDATA &s = StreamBuffer[i];
    if (s.Status != 1) return true;
    if ((s.ResidentFlag == TO_VOICE) != (a < 2)) return true;
    return a == 0 && s.iStatus == 2;
}

void SOUND_HandlePreTransfer(int i)
{
    if (IOPRequestLoad != -1) return;
    STREAMDATA &s = StreamBuffer[i];
    s.iStatus = 5;
    const int stat = StartStream(i, s.USR_SPUChannel, s.USR_StrID, s.USR_LInfo, s.USR_AR);
    if (s.ResidentFlag == TO_VOICE) SPU_KeyStatus[s.USR_SPUChannel] = stat == -1 ? 0 : 2;
    if (stat != -1) SetIOPRequest(i);
}

void SOUND_UpdateMemoryEndPosition(int i)
{
    const STREAMDATA &s = StreamBuffer[i];
    const int index = GetFileID(s.FileID);
    if (index < 0) return;
    if (s.ResidentFlag == TO_EE) StreamEEAddress += JADPCM[index].PlaySize;
    else if (s.ResidentFlag == TO_IOP) StreamIOPAddress += JADPCM[index].PlaySize;
    else if (s.ResidentFlag == TO_SPU) StreamMemoryEnd += (s.TranSize + 15) & ~15u;
}

// Where the voice plays: when it has gone over to the other half, the half it left is free for the next piece.
void SOUND_CheckForHalfBufferPlayed(int i)
{
    const STREAMDATA &s = StreamBuffer[i];
    const u32 SPUStart = s.SPUAddress, pos = SPUStart + s.IOPBufferHalfSize, SPUEnd = SPUStart + s.IOPBufferHalfSize * 2;
    const u32 StreamAddress = sceSdGetAddr(voice_of(s.SPUChannel) | SD_VA_NAX);
    if (StreamAddress < SPUStart || StreamAddress > SPUEnd) return;
    const auto loop_at = [&s](u32 at) {
        sceSdSetAddr(voice_of(s.SPUChannel) | SD_VA_LSAX, at);
        if (s.Ch2Flag != 0) sceSdSetAddr(voice_of(s.SPUChannel2) | SD_VA_LSAX, at);
    };
    bool wanted = false;
    if (s.PlayingHalf == 0) {
        loop_at(pos);
        wanted = StreamAddress > pos && StreamAddress < SPUEnd;
    } else if (s.PlayingHalf == 1) {
        loop_at(SPUStart);
        wanted = StreamAddress < pos;
    } else if (s.PlayingHalf == 3) {
        loop_at(StreamAddress < pos ? pos : SPUStart);
    }
    if (wanted) {
        SOUND_CopyValues(i, 0);
        SetIOPRequest(i);
    }
}

void SOUND_CheckStreamSPUStatus(int i)
{
    if (sceSdGetParam(voice_of(StreamBuffer[i].SPUChannel) | SD_VP_ENVX) == 0) SOUND_StopStream(i, 0);
}

// a tick: which voices sound
void GetChannelStatus()
{
    if (!LenTest) return;
    LenTest = false;
    for (int i = 0; i < CHANNELS; i++) {
        if (SPU_KeyStatus[i] == 2) continue;
        if (SPU_KeyStatus[i] == 3 || sceSdGetParam(voice_of(i) | SD_VP_ENVX) != 0) {
            SPU_KeyStatus[i] = 1;
        } else {
            SPU_KeyStatus[i] = 0;
            SPU_LoopCounter[i] = 0;
        }
    }
}

void SOUND_GetActiveStreamInfo()
{
    for (int i = 0; i < UserMaxStreams; i++) {
        STREAMDATA &s = StreamBuffer[i];
        if (s.Status != 1 || s.ResidentFlag != TO_VOICE) continue;
        s.SPUCurrent = sceSdGetAddr(voice_of(s.SPUChannel) | SD_VA_NAX);
        s.KeyStat = sceSdGetParam(voice_of(s.SPUChannel) | SD_VP_ENVX);
    }
}

// sounds that are to go round a given number of times
void SOUND_UpdateLoopingSFX()
{
    for (int core = 0; core < 2; core++) {
        u32 koff = 0;
        const u32 voicestat = sceSdGetSwitch((u16)(core | SD_S_ENDX));
        for (int channel = 0; channel < 24; channel++) {
            const int at = core * 24 + channel;
            if (SPU_KeyStatus[at] != 1 || SPU_LoopCounter[at] == 0) continue;
            if (SPU_LoopCounter[at] == 1) {
                sceSdSetAddr(voice_of(at) | SD_VA_LSAX, 0x5000);
                SPU_LoopCounter[at] = -1;
            } else if (voicestat >> channel & 1) {
                if (SPU_LoopCounter[at] == -1) {
                    sceSdSetParam(voice_of(at) | SD_VP_ADSR2, 0x1fc0);
                    koff |= 1u << channel;
                    SPU_LoopCounter[at] = 0;
                } else {
                    SPU_LoopCounter[at]--;
                }
            }
        }
        if (koff != 0) {
            key_off(core, koff);
            SOUND_DelayKeyOnOff();
        }
        sceSdSetSwitch((u16)(core | SD_S_ENDX), 0);
    }
}

// two streams begin at pitch 0 and get it together, when both are there: left and right
void CheckTwoStreamsStatus()
{
    if (StereoStarted == 0) return;
    bool ch1 = false, ch2 = false;
    for (int i = 0; i < UserMaxStreams; i++) {
        const STREAMDATA &s = StreamBuffer[i];
        if (s.Status == 0 || s.iStatus != 0) continue;
        if (s.SPUChannel == StereoChan1) ch1 = true;
        else if (s.SPUChannel == StereoChan2) ch2 = true;
    }
    if (!ch1 || !ch2) return;
    SOUND_SetChannelPitch(StereoChan1, StereoPitch);
    SOUND_SetChannelPitch(StereoChan2, StereoPitch);
    StereoStarted = 0;
}

void update_streams()
{
    LoadEECounter = MyCounter;
    for (int a = 0; a < 3; a++) {
        for (int i = 0; i < UserMaxStreams; i++) {
            if (SPU_DMA_TRANS_FLAG || !CD_IDLE || USR_HALT_MULTISTREAM || IOPRequestLoad != -1 || SOUND_CheckUpdate(i, a)) continue;
            STREAMDATA &s = StreamBuffer[i];
            if (s.iStatus == 2) {
                SOUND_CopyValues(i, 0);
                SOUND_HandlePreTransfer(i);
            } else if (s.iStatus == 6 || s.iStatus == 1) {
                SOUND_CopyValues(i, 0);
                SetIOPRequest(i);
            } else if (s.iStatus == 0) {
                if (s.ResidentFlag == TO_VOICE) {
                    SOUND_CheckForHalfBufferPlayed(i);
                    SOUND_CheckStreamSPUStatus(i);
                } else if (s.PlayingHalf == 3) {
                    SOUND_UpdateMemoryEndPosition(i);
                    s.ResidentFlag = TO_VOICE;
                    s.Status = 0;
                } else {
                    SOUND_CopyValues(i, 0);
                    SetIOPRequest(i);
                }
            }
        }
    }
}

void pass()
{
    GetChannelStatus();
    SOUND_GetActiveStreamInfo();
    SOUND_UpdateLoopingSFX();
    bool brought = false;
    if (E_CDErrorCheck == 0) {
        if (I_CDErrorCheck == 0) CheckTwoStreamsStatus();
        SOUND_HandleCDEvent();
        brought = SOUND_CheckForEERequest();
    }
    if (!brought && E_CDErrorCheck == 0 && StreamBusy == 0 && UserMaxStreams != 0) update_streams();
    UpdateVolumes();
    if (SOUND_WaitEEAddress != 0) {
        SOUND_TransferDataToEE(&SOUND_WaitCounter, SOUND_WaitEEAddress, 4);
        SOUND_WaitCounter = (SOUND_WaitCounter + 1) & 0xff;
    }
}

// Passes, until none is due. One that is due is made first, and only then is "done" from the chip or the disc heard, which makes another one due;
// from both, two. A volume's glide is counted in passes, so their number is the PS2's.
void run()
{
    if (!g_running) return;
    for (;;) {
        int due = g_wake;
        if (!due) due = deliver();
        if (!due) return;
        g_wake = due > 1;
        pass();
    }
}

// ---- the answer ----
void SOUND_GetStatus()
{
    int count = 0;
    for (int a = 0; a < UserMaxStreams; a++) {
        const STREAMDATA &s = StreamBuffer[a];
        if (s.Status != 1) continue;
        aret[count + 1] = s.SPUChannel << 10 | a << 4 | (s.PlayingHalf == 2 ? 0 : s.PlayingHalf) << 2 | (cd_stream == a ? cd_stage : 0) | s.KeyStat << 16;
        aret[count + 2] = s.SPUCurrent;
        const bool active = s.iStatus == 0 || s.iStatus == 7 || (s.iStatus == 1 && s.ResidentFlag != TO_VOICE);
        aret[count + 3] = s.FileID | (active ? 0x80000000 : 0);
        aret[count + 4] = s.ResidentFlag;
        aret[count + 5] = s.ResidentFlag != TO_IOP ? s.SPUAddress : s.IOPCurrentAddress;
        aret[count + 6] = s.FileSeek - s.FileStart;
        count += 6;
    }
    aret[0] = count / 6;
    aret[count + 1] = ++Cntr1;
    aret[count + 2] = StreamBusy == 2 ? -1 : IOPRequestLoad;
    aret[count + 3] = StreamBusy != 0;
    aret[count + 4] = StreamMemoryEnd;
    aret[count + 5] = StereoStarted;
    for (int a = 0; a < 3; a++) {
        u32 c = 0;
        for (int b = 0; b < 16; b++) {
            const u8 d = SPU_KeyStatus[a * 16 + b];
            c = c << 2 | (d == 3 ? 1 : d);
        }
        aret[count + 6 + a] = c;
    }
    aret[count + 9] = EXT_LD_IOP_ADDR;
    aret[count + 10] = EXT_LD_SIZE;
    aret[count + 11] = EXT_LD_CNTR;
    int b = count + 12;
    for (int a = 0; a < 9; a++) {
        aret[b + a] = EXT_LD_SEEK[a];
        aret[b + 9 + a] = EXT_LD_ID[a];
        aret[b + 18 + a] = EXT_LD_PLAYSIZE[a];
        aret[b + 27 + a] = EXT_LD_LSN[a];
    }
    b += 36;
    aret[b] = EXT_LD_CHAIN_COUNT;
    aret[b + 1] = EXT_LD_CHAIN_POS;
    aret[b + 2] = MaxIOPRAM;
    aret[b + 3] = (SOUND_FILE_COUNT << 8) + SOUND_FILE_SOURCE;
    aret[b + 4] = SOUND_FILE_SIZE;
    aret[b + 5] = SOUND_FILE_LSN;
    aret[b + 6] = EXT_LD_REMAIN;
    aret[b + 7] = EXT_LD_OFFSET;
    aret[b + 8] = StreamEEAddress;
    aret[b + 9] = StreamIOPAddress;
    aret[b + 10] = E_CDErrorCheck | I_CDErrorCheck << 1 | CDCheck << 2;
    aret[b + 11] = EXT_LD_DEST;
    aret[b + 12] = 0;                   // DTS: off
    aret[b + 13] = EE_LastTranSize;
    aret[b + 14] = EE_TranCount;
    aret[b + 15] = 0;                   // plain PCM: its buffer, size and place, none
    aret[b + 16] = 0;
    aret[b + 17] = 0;
    aret[b + 18] = 2;
    aret[b + 19] = UserMaxStreams;
    for (int a = 0; a < UserMaxStreams; a++) aret[b + 20 + a] = StreamBuffer[a].IOPAddress;
}

// ---- the game's sounds ----
// `Offset` (command 0's last word) is not used
void SOUND_PlaySFX(int ID, int Channel, int VolL, int VolR, int Pitch, int AR, int Loop)
{
    SOUND_StopStream(Channel + 64, 0);
    SPU_LoopCounter[Channel] = Loop;
    const ADPCM_SPOTINFO *SFX = nullptr;
    for (u32 i = 0; i < MAX_SPOT_FX && !SFX; i++)
        if (JSPOTFX[i].ID == (u32)ID) SFX = &JSPOTFX[i];
    if (!SFX || SFX->SPUAddress == (u32)-1) return;
    SPU_KeyStatus[Channel] = 3;
    SetVoiceData(Channel, Pitch, VolL, VolR, SFX->SPUAddress, AR);
    if (SOUND_SFXAllowKeyOn == 0) {
        key_on(SOUND_GetCore(Channel), voice_bit(Channel));
        SOUND_DelayKeyOnOff();
    }
}

void stop_sound(int Channel)
{
    key_off(SOUND_GetCore(Channel), voice_bit(Channel));
    SPU_VolFade[Channel] = 1;
    SPU_VolSetL[Channel] = SPU_VolSetR[Channel] = SPU_VolL[Channel] = SPU_VolR[Channel] = 0;
    SOUND_DelayKeyOnOff();
}

// the place of a sound in the chip's memory
void SOUND_PatchSFX(int ID, u32 SPUAddr)
{
    if (!SPOTFX_List_Allocated) return;
    ADPCM_SPOTINFO *spare = nullptr;
    for (u32 i = 0; i < MAX_SPOT_FX; i++) {
        if (JSPOTFX[i].ID == (u32)ID) return;
        if (JSPOTFX[i].ID == (u32)-1 && !spare) spare = &JSPOTFX[i];
    }
    if (spare) *spare = {(u32)ID, SPUAddr};
}

void SOUND_FreeAllSpotFXIDs()
{
    if (!SPOTFX_List_Allocated) return;
    for (u32 i = 0; i < MAX_SPOT_FX; i++) JSPOTFX[i].ID = -1;
}

void SOUND_FreeSpotFXID(u16 ID)
{
    for (u32 i = 0; i < MAX_SPOT_FX; i++)
        if (JSPOTFX[i].ID == ID) {
            JSPOTFX[i].ID = -1;
            return;
        }
}

void SOUND_AllocateSpotFXMemory(int maxfx)
{
    if (maxfx == 0 || SPOTFX_List_Allocated) return;
    const u32 addr = AllocSysMemory(sizeof(ADPCM_SPOTINFO) * maxfx);
    if (addr == 0) return;
    SPOTFX_List_Allocated = true;
    MAX_SPOT_FX = maxfx;
    JSPOTFX = (ADPCM_SPOTINFO *)(g_mem + addr);
    SOUND_FreeAllSpotFXIDs();
}

void SOUND_FreeSpotFXMemory()
{
    if (!SPOTFX_List_Allocated) return;
    SOUND_FreeAllSpotFXIDs();
    SPOTFX_List_Allocated = false;
    MAX_SPOT_FX = 0;
    FreeSysMemory((u32)((u8 *)JSPOTFX - g_mem));
}

// ---- the table of files ----
void clear_file(ADPCMFILE &File)
{
    if (File.FileName != 0) FreeSysMemory(File.FileName);
    File.ID = -1;
    File.FileName = 0;
    File.size = File.offset = File.PlaySize = File.PlayOffset = 0;
}

void SOUND_SetFileInfo(int id, u32 lsn, u32 size, int source, u32 offset)
{
    if (MAX_ADPCM_FILES == 0 || FILE_COUNTER == MAX_ADPCM_FILES) return;
    ADPCMFILE *File = nullptr;
    for (u32 i = 0; i < MAX_ADPCM_FILES && !File; i++) {
        if (JADPCM[i].ID == (u32)-1) File = &JADPCM[i];     // the first empty place, whether the number stands after it or not, as the PS2's
        else if (JADPCM[i].ID == (u32)id) return;
    }
    if (!File || offset > size) return;
    File->lsn = lsn;
    File->size = size;
    File->Source = source;
    File->FileName = 0;
    File->offset = File->PlayOffset = offset;
    File->PlaySize = size - offset;
    File->ID = id;
    FILE_COUNTER++;
}

void SOUND_FreeFileID(u16 ID)
{
    if (!ADPCM_FileList_Allocated || FILE_COUNTER == 0) return;
    const int index = GetFileID(ID);
    if (index < 0) return;
    for (int j = 0; j < STREAMS; j++)
        if (StreamBuffer[j].Status != 0 && StreamBuffer[j].FileID == ID) SOUND_StopStream(j, 0);
    clear_file(JADPCM[index]);
    FILE_COUNTER--;
}

void SOUND_FreeAllFileIDs()
{
    if (!ADPCM_FileList_Allocated || FILE_COUNTER == 0) return;
    for (int i = 0; i < CHANNELS; i++) SOUND_StopStream(i + 64, 0);
    for (u32 i = 0; i < MAX_ADPCM_FILES; i++) clear_file(JADPCM[i]);
    FILE_COUNTER = 0;
}

void SOUND_AllocateFileMemory(int maxfiles)
{
    if (maxfiles == 0 || ADPCM_FileList_Allocated) return;
    const u32 addr = AllocSysMemory(sizeof(ADPCMFILE) * maxfiles);
    if (addr == 0) return;
    ADPCM_FileList_Allocated = true;
    JADPCM = (ADPCMFILE *)(g_mem + addr);
    MAX_ADPCM_FILES = maxfiles;
    FILE_COUNTER = 0;
    for (u32 i = 0; i < MAX_ADPCM_FILES; i++) {
        JADPCM[i].FileName = 0;
        clear_file(JADPCM[i]);
    }
}

void SOUND_FreeFileMemory()
{
    if (!ADPCM_FileList_Allocated) return;
    SOUND_FreeAllFileIDs();
    ADPCM_FileList_Allocated = false;
    MAX_ADPCM_FILES = 0;
    FILE_COUNTER = 0;
    FreeSysMemory((u32)((u8 *)JADPCM - g_mem));
}

void SOUND_StoreHOST0FileName(u16 id, const char *name, u32 room)
{
    const int index = GetFileID(id);
    if (index < 0) return;
    const u32 length = (u32)strnlen(name, room - 1), addr = AllocSysMemory(length);
    if (addr == 0) return;
    JADPCM[index].FileName = addr;
    memcpy(g_mem + addr, name, length);
    mem8(addr + length) = 0;
}

void SOUND_SetFileOffsetAndPlaySize(int ID, u32 offset, u32 size)
{
    const int index = GetFileID(ID);
    if (index < 0) return;
    ADPCMFILE &File = JADPCM[index];
    if (offset + size > File.size) return;
    File.PlaySize = size == 0 ? File.size - File.offset : size;
    File.PlayOffset = size == 0 ? File.offset : offset;
}

void SOUND_GetFileIDInfo(u32 count, u32 FileID)
{
    const ADPCMFILE &File = file_at(GetFileID(FileID));
    SOUND_FILE_LSN = File.lsn;
    SOUND_FILE_SIZE = File.size;
    SOUND_FILE_SOURCE = File.Source;
    SOUND_FILE_COUNT = count;
}

// files played one after another: `Count` times a file's number, how much of it (0: all) and from where, the two in halves
void SOUND_ChainStreams(int Chan, int Count, const u16 *data)
{
    STREAMDATA &s = StreamBuffer[Chan];
    if (s.LoopInfo == TO_SPU || Count > 8) return;
    for (int j = 1; j <= Count; j++, data += 5) {
        const int FileIndex = GetFileID(data[0]);
        u32 PlaySize = (u32)data[1] << 16 | data[2], FileSeek = (u32)data[3] << 16 | data[4];
        if (FileIndex >= 0 && PlaySize == 0) {
            PlaySize = JADPCM[FileIndex].PlaySize;
            FileSeek = JADPCM[FileIndex].PlayOffset;
        }
        if (FileIndex < 0 || PlaySize + FileSeek > JADPCM[FileIndex].size) {
            s.ChainCount = 0;
            return;
        }
        s.ChainList[j] = data[0];
        s.ChainPlaySize[j] = PlaySize;
        s.ChainFileSize[j] = JADPCM[FileIndex].size;
        s.ChainFileSeek[j] = FileSeek;
    }
    s.ChainCount = (u8)Count;
}

// ---- the streams' buffers ----
void SOUND_AllocateStreamBuffer(int i, u32 spuaddr, u32 size)
{
    STREAMDATA &s = StreamBuffer[i];
    if (s.MemoryAllocated != 0) return;
    s.IOPAddress = AllocSysMemory(size);
    if (s.IOPAddress == 0) return;
    s.MemoryAllocated = 1;
    s.MaxSize = s.AllocSize = size;
    s.AllocHalfSize = size / 2;
    s.AllocSPUAddress = spuaddr;
}

void SOUND_ResizeStreamBuffer(int i, u32 size)
{
    STREAMDATA &s = StreamBuffer[i];
    if (s.MemoryAllocated != 1 || s.MaxSize < size) return;
    s.AllocSize = size == 0 ? s.MaxSize : size;
    s.AllocHalfSize = s.AllocSize / 2;
}

void free_stream_buffer(int i)
{
    if (!StreamBuffer[i].MemoryAllocated) return;
    SOUND_StopStream(i, 0);
    FreeSysMemory(StreamBuffer[i].IOPAddress);
    StreamBuffer[i].IOPAddress = 0;
    StreamBuffer[i].MemoryAllocated = 0;
}

void SOUND_GetMaxIOPRAM()
{
    u32 mem = QueryMaxFreeMemSize();
    MaxIOPRAM = mem & ~63u;
}

// ---- effects ----
void SOUND_EnableEffects(int core, int type, int depl, int depr, int delay, int feedback)
{
    static const u32 ReverbSizes[10] = {0, 0x26c0, 0x1f40, 0x4840, 0x6fe0, 0xade0, 0xf6c0, 0x18040, 0x18040, 0x3c00};
    const int b = (core + 1) & 1;
    CurrentReverbAddr[core] = CurrentReverb[b] != 0 && CurrentReverbAddr[b] == 0x1fffff ? 0x1dffff : 0x1fffff;
    CurrentReverb[core] = type;
    // The game asks with 0x100 in the number (clear the effect's memory first), and the PS2's then reads its table far past the end, in the
    // marks of the voices a fault of the disc has stopped: 0, but for such a fault.
    if (type < 10) {
        CurrentReverbSize[core] = ReverbSizes[type];
    } else {
        const int at = 2 * (type - 0x100) + 18;
        CurrentReverbSize[core] = at >= 0 && at + 1 < CHANNELS ? SPU_CDError[at] | SPU_CDError[at + 1] << 16 : 0;
    }
    sceSdSetAddr((u16)(core | SD_A_EEA), CurrentReverbAddr[core]);
    sceSdSetEffectAttr(core, type, 0, 0, delay, feedback);
    sceSdClearEffectWorkArea(core);
    sceSdSetCoreAttr((u16)(core | SD_C_EFFECT_ENABLE), 1);
    sceSdSetParam((u16)(core | SD_P_EVOLL), (u16)depl);
    sceSdSetParam((u16)(core | SD_P_EVOLR), (u16)depr);
}

void SOUND_DisableEffects(int core)
{
    SOUND_EnableEffects(core, 0, 0, 0, 0, 0);
    CurrentReverbSize[core] = 0;
    sceSdSetCoreAttr((u16)(core | SD_C_EFFECT_ENABLE), 0);
}

void SOUND_SetEffectMasterVolume(int core, int voll, int volr)
{
    sceSdSetParam((u16)(core | SD_P_EVOLL), (u16)voll);
    sceSdSetParam((u16)(core | SD_P_EVOLR), (u16)volr);
}

// the voices that go through the effect
void set_effect_voices(int core, u32 voices)
{
    g_ReverbChans[core] = voices;
    sceSdSetSwitch((u16)(core | SD_S_VMIXEL), voices);
    sceSdSetSwitch((u16)(core | SD_S_VMIXER), voices);
}

void SOUND_InitSPU()
{
    sceSdInit(0);
    sceSdSetCoreAttr(SD_C_SPDIF_MODE, 0);
    for (u16 core = 0; core < 2; core++) {
        sceSdSetParam(core | SD_P_MVOLL, 0x3fff);
        sceSdSetParam(core | SD_P_MVOLR, 0x3fff);
    }
    g_ReverbChans[0] = g_ReverbChans[1] = 0;
}

// a block of the driver's memory into the chip's: a bank of sounds
void SOUND_TransIOPToSPU(u32 IOPAddress, u32 SPUAddress, u32 Size)
{
    if (SOUND_CheckSPUMemory(SPUAddress, Size) == 0 && mem_holds(IOPAddress, Size)) spu2_write(SPUAddress, g_mem + IOPAddress, Size);
}

// ---- pause ----
// what the game pauses: every voice stands still at pitch 0 and is silent
void SOUND_Pause()
{
    for (int i = 0; i < UserMaxStreams; i++) {
        STREAMDATA &s = StreamBuffer[i];
        if (s.Status != 1 || s.ResidentFlag != TO_VOICE) continue;
        const u8 mark = I_CDErrorCheck == 0 ? 1 : 2;
        if (mark == 2 && SOUND_PauseStreamCheck[s.SPUChannel] == 2) continue;
        if (s.Ch2Flag == 1) {
            SPU_PausePitch[s.SPUChannel2] = (u16)s.Pitch;
            SOUND_PauseStreamCheck[s.SPUChannel2] = mark;
        }
        SPU_PausePitch[s.SPUChannel] = (u16)s.Pitch;
        s.Pitch = 0;
        SOUND_PauseStreamCheck[s.SPUChannel] = mark;
    }
    for (int i = 0; i < CHANNELS; i++) {
        if (SOUND_PauseStreamCheck[i] == 0) SPU_PausePitch[i] = sceSdGetParam(voice_of(i) | SD_VP_PITCH);
        SPU_CDError[i] = 0;
    }
    for (int i = 0; i < CHANNELS; i++) sceSdSetParam(voice_of(i) | SD_VP_PITCH, 0);
    for (int i = 0; i < 24; i++) {
        for (int core = 0; core < 2; core++) {
            sceSdSetParam((u16)SD_VOICE(core, i) | SD_VP_VOLL, 0);
            sceSdSetParam((u16)SD_VOICE(core, i) | SD_VP_VOLR, 0);
        }
    }
}

void SOUND_Resume()
{
    for (int i = 0; i < CHANNELS; i++)
        if (SOUND_PauseStreamCheck[i] == 0 && SPU_CDError[StreamBuffer[i].SPUChannel] == 0) sceSdSetParam(voice_of(i) | SD_VP_PITCH, SPU_PausePitch[i]);

    // the tracks of one file go on from the same place
    for (int i = 0; i < UserMaxStreams; i++) {
        const STREAMDATA &s = StreamBuffer[i];
        if (s.ParentChildFlag != 1 || s.Status != 1) continue;
        const u32 at = sceSdGetAddr(voice_of(s.SPUChannel) | SD_VA_NAX), SPUOffset = at - s.SPUAddress;
        if (s.Ch2Flag == 1) sceSdSetAddr(voice_of(s.SPUChannel2) | SD_VA_NAX, at);
        for (int a = 0; a < UserMaxStreams; a++) {
            const STREAMDATA &t = StreamBuffer[a];
            if (t.ParentStream != s.ParentStream || t.Status != 1 || a == i) continue;
            sceSdSetAddr(voice_of(t.SPUChannel) | SD_VA_NAX, t.SPUAddress + SPUOffset);
            // the first stream's second voice again, to the other's place, as the PS2's
            if (s.Ch2Flag == 1) sceSdSetAddr(voice_of(s.SPUChannel2) | SD_VA_NAX, t.SPUAddress + SPUOffset);
        }
    }

    // the streams all at once, so that two sides of one sound stay together
    struct {
        u16 entry, pitch;
    } JPB[2 * STREAMS];
    int S_Counter = 0;
    for (int i = 0; i < UserMaxStreams; i++) {
        STREAMDATA &s = StreamBuffer[i];
        if (s.Status != 1 || s.ResidentFlag != TO_VOICE) continue;
        const int SPUChan = s.SPUChannel;
        if (I_CDErrorCheck == 1) {
            SPU_CDError[SPUChan] = 1;
        } else if (SOUND_PauseStreamCheck[SPUChan] != 0) {
            JPB[S_Counter++] = {(u16)(voice_of(SPUChan) | SD_VP_PITCH), SPU_PausePitch[SPUChan]};
            if (s.Ch2Flag == 1) {
                JPB[S_Counter++] = {(u16)(voice_of(s.SPUChannel2) | SD_VP_PITCH), SPU_PausePitch[SPUChan]};
                SOUND_PauseStreamCheck[s.SPUChannel2] = 0;
            }
            s.Pitch = (s16)SPU_PausePitch[SPUChan];
            SOUND_PauseStreamCheck[SPUChan] = 0;
        }
    }
    for (int i = 0; i < S_Counter; i++) sceSdSetParam(JPB[i].entry, JPB[i].pitch);
    for (int i = 0; i < 24; i++) {
        for (int core = 0; core < 2; core++) {
            sceSdSetParam((u16)SD_VOICE(core, i) | SD_VP_VOLL, (u16)SPU_VolL[i + 24 * core]);
            sceSdSetParam((u16)SD_VOICE(core, i) | SD_VP_VOLR, (u16)SPU_VolR[i + 24 * core]);
        }
    }
}

// ---- the packet ----
void SOUND_InitStreamData(int type, int maxfiles, int maxsfx)
{
    EXTERNAL_CDLOAD = (u8)type;
    EXTERNAL_CDLOAD_FLAG = true;
    SOUND_AllocateFileMemory(maxfiles);
    SOUND_AllocateSpotFXMemory(maxsfx);
    StereoStarted = StereoChan1 = StereoChan2 = 0;
    StereoPitch = 0;
    for (STREAMDATA &s : StreamBuffer) {
        s.Error = 0;
        s.Status = 0;
        s.VolL = s.VolR = 0;
        s.IOPAddress = 0;
        s.MemoryAllocated = 0;
        s.PlayingHalf = 0;
        s.iStatus = 3;
        s.ParentStream = -1;
    }
    memset(SOUND_PauseStreamCheck, 0, sizeof SOUND_PauseStreamCheck);
    if (!g_running) g_blocks[HEAP_END - 0xA000] = 0x4000;    // the stack of the thread that is not here, for the game's question of free memory
    g_spu_heard = true;
    g_running = true;
}

void SOUND_SdRemote(int command, u32 arg1, u32 arg2)
{
    if (command == 1) sceSdSetParam((u16)arg1, (u16)arg2);
    else if (command == 2) sceSdSetSwitch((u16)arg1, arg2);
    else if (command == 3 || command == 4) sceSdSetAddr((u16)arg1, arg2);
}

// What a command's words name, so that a wrong number is left alone and not written over the driver's tables: the word's place, and how many there are
// of its kind.
struct Limit {
    int command, word, count;
};
const Limit kLimits[] = {
    {0, 1, CHANNELS},  {57, 1, CHANNELS}, {4, 0, CHANNELS},   {2, 0, CHANNELS},  {203, 0, CHANNELS}, {3, 0, CHANNELS},  {24, 0, CHANNELS}, {25, 0, CHANNELS},
    {63, 0, CHANNELS}, {64, 1, CHANNELS}, {17, 0, CHANNELS},  {17, 1, CHANNELS}, {44, 1, CHANNELS},  {67, 0, STREAMS},  {15, 0, STREAMS},  {13, 0, STREAMS},
    {71, 0, STREAMS},  {74, 0, STREAMS},  {27, 0, STREAMS},   {46, 0, STREAMS},  {64, 0, STREAMS},   {66, 0, STREAMS},  {68, 0, STREAMS},  {19, 0, 2},
    {20, 0, 2},        {21, 0, 2},        {22, 0, 2},         {23, 0, 2},        {201, 0, 2},
};

bool words_right(int f, const u16 *dt)
{
    for (const Limit &l : kLimits) {
        if (l.command != f || dt[l.word] < l.count) continue;
        static int told;
        if (told++ < 20) fprintf(iop_log(), "sound driver: command %d with %d for its word %d is left alone\n", f, dt[l.word], l.word);
        return false;
    }
    return true;
}

void command(int f, u16 (&dt)[256])
{
    const auto two = [&dt](int at) { return (u32)dt[at] << 16 | dt[at + 1]; };      // a number of 32 bits in two words
    switch (f) {
    case 0:
    case 57: SOUND_PlaySFX(dt[0], dt[1], dt[2], dt[3], dt[4], dt[5], dt[6]); break;
    case 1: SOUND_PlayStream(dt[1], dt[2], dt[3], dt[0], dt[4], dt[5], dt[6]); break;
    case 2: SOUND_SetChannelVolume(dt[0], dt[1], dt[2]); break;
    case 3: SOUND_SetChannelPitch(dt[0], dt[1]); break;
    case 4: stop_sound(dt[0]); break;
    case 5: SOUND_StopStream(dt[0], 0); break;
    case 7: SOUND_InitSPU(); break;
    case 9:
        LoadFromEE = dt[0];
        if (LoadFromEE != 0xffff) {
            LastLoadCheck = dt[1];
            StreamBusy = 2;
        }
        SOUND_GetStatus();
        break;
    case 10: SOUND_Pause(); break;
    case 11: SOUND_Resume(); break;
    case 12: SOUND_InitStreamData(dt[0], dt[1], dt[2]); break;
    case 13: SOUND_AllocateStreamBuffer(dt[0], two(1), two(3)); break;
    case 14: StreamMemoryEnd = two(0); break;
    case 15: free_stream_buffer(dt[0]); break;
    case 16:
        if (dt[0] < STREAMS) UserMaxStreams = dt[0];
        break;
    case 17:
        StereoChan1 = dt[0];
        StereoChan2 = dt[1];
        StereoPitch = dt[2];
        StereoStarted = 1;
        break;
    case 18: StereoStarted = 0; break;
    case 19: SOUND_EnableEffects(dt[0], dt[1], dt[2], dt[3], dt[4], dt[5]); break;
    case 20: SOUND_DisableEffects(dt[0]); break;
    case 21: SOUND_SetEffectMasterVolume(dt[0], dt[1], dt[2]); break;
    case 22: set_effect_voices(dt[0], 0xffffff); break;
    case 23: set_effect_voices(dt[0], 0); break;
    case 24: set_effect_voices(SOUND_GetCore(dt[0]), g_ReverbChans[SOUND_GetCore(dt[0])] | voice_bit(dt[0])); break;
    case 25: set_effect_voices(SOUND_GetCore(dt[0]), g_ReverbChans[SOUND_GetCore(dt[0])] & ~voice_bit(dt[0])); break;
    case 27: SOUND_ChainStreams(dt[0], dt[1], &dt[2]); break;
    case 28: SOUND_PatchSFX(dt[0], two(1)); break;
    case 29:
    case 31: SOUND_FILE_SIZE = 0; break;        // a file by its name: the port's disc is not asked that way
    case 30: SOUND_SetFileInfo(dt[0], two(1), two(3), dt[5], two(6)); break;
    case 32: SOUND_FreeFileID(dt[0]); break;
    case 33: SOUND_FreeAllFileIDs(); break;
    case 34: SOUND_StoreHOST0FileName(dt[0], (const char *)&dt[1], sizeof dt - 2); break;
    case 35: SOUND_AllocateFileMemory(dt[0]); break;
    case 36: SOUND_FreeFileMemory(); break;
    case 37: SOUND_AllocateSpotFXMemory(dt[0]); break;
    case 38: SOUND_FreeSpotFXMemory(); break;
    case 39: SOUND_FreeAllSpotFXIDs(); break;
    case 40: SOUND_FreeSpotFXID(dt[0]); break;
    case 41: SOUND_SetFileOffsetAndPlaySize(dt[0], two(1), two(3)); break;
    case 42:
        if (dt[0] >= 1 && dt[0] <= 3) g_disc_heard = true;
        break;
    case 43: SOUND_SetStreamParent_Int(dt[0], dt[1], two(2)); break;
    case 44: SOUND_SetStreamChild_Int(dt[0], dt[1], dt[2], dt[3], dt[4], two(5)); break;
    case 45: SOUND_GetMaxIOPRAM(); break;
    case 46: SOUND_StreamAllowKeyOn(dt[0]); break;
    case 47: SOUND_StreamDisableKeyOn(dt[0]); break;
    case 48: SOUND_SetStreamTrack_Int(dt[0], dt[1]); break;
    case 49: StreamEEAddress = two(0); break;
    case 50: StreamIOPAddress = two(0); break;
    case 51: SOUND_GetFileIDInfo(dt[0], dt[1]); break;
    case 52: SOUND_TransIOPToSPU(two(0), two(2), two(4)); break;
    case 53: SOUND_RestartFromCDError(); break;
    case 54: SOUND_EXTERNAL_CDErrorPause(); break;
    case 55: CDCheck = 0; break;                // is there a disc in the drive: there always is
    case 56: SOUND_EXTERNAL_CDErrorRestart(); break;
    case 58: g_disc_heard = false; break;
    case 59: g_spu_heard = false; break;
    case 60:
        g_spu_heard = true;
        SPU_DMA_TRANS_FLAG = false;
        break;
    case 62: SOUND_SFXAllowKeyOn = dt[0]; break;
    case 63: SOUND_KeyOnBitmask[SOUND_GetCore(dt[0])] |= voice_bit(dt[0]); break;
    case 64: SOUND_StreamAddSPUChannel(dt[0], dt[1], dt[2], dt[3]); break;
    case 65:
        if (dt[0] < 2) sceSdSetCoreAttr(SD_C_SPDIF_MODE, dt[0]);
        break;
    case 66:
        if (SOUND_CheckStream(dt[0]) == 0 && StreamBuffer[dt[0]].Status == 1 && StreamBuffer[dt[0]].ResidentFlag == TO_EE) StreamBuffer[dt[0]].SPUAddress = two(1);
        break;
    case 67: SOUND_AppendStream(dt[0], dt[1]); break;
    case 68:
        if (SOUND_CheckStream(dt[0]) == 0 && StreamBuffer[dt[0]].Status == 1 && StreamBuffer[dt[0]].iStatus == 2) StreamBuffer[dt[0]].LoadSource = (s8)dt[1];
        break;
    case 71: SOUND_ResizeStreamBuffer(dt[0], two(1)); break;
    case 73: SOUND_WaitEEAddress = two(0); break;
    case 74: SOUND_SetStreamStartPosition(dt[0], two(1)); break;
    case 200: SOUND_SdRemote(dt[0], two(1), two(3)); break;
    case 201: sceSdSetEffectAttr(dt[0], dt[1], (s16)dt[2], (s16)dt[3], dt[4], dt[5]); break;
    case 202: EXTERNAL_CDLOAD = (u8)dt[0]; break;
    case 203: SOUND_SetSmoothChannelVolume(dt[0], dt[1], dt[2], dt[3]); break;
    }
}

// a count, then so many times {a command, the number of its words, the words}
void AdpcmSetParam(const u16 *jdata, u32 words)
{
    u16 dt[256] = {};
    const int b = words ? (s16)jdata[0] : 0;
    u32 at = 1;
    for (int i = 0; i < b; i++) {
        if (at + 2 > words || jdata[at + 1] > 256 || at + 2 + jdata[at + 1] > words) {
            fprintf(iop_log(), "sound driver: a packet of %d commands ends within its command %d\n", b, i);
            break;
        }
        const int f = (s16)jdata[at], length = jdata[at + 1];
        memcpy(dt, jdata + at + 2, length * sizeof(u16));
        at += 2 + length;
        if (words_right(f, dt)) command(f, dt);
    }
    for (int i = 0; i < 2; i++) {
        if (!SOUND_KeyOnBitmask[i]) continue;
        key_on(i, SOUND_KeyOnBitmask[i]);
        SOUND_KeyOnBitmask[i] = 0;
        SOUND_DelayKeyOnOff();
    }
}

// ---- the port's side ----
bool g_on;
std::mutex g_lock;                  // one packet, one tick or one block of data at a time
std::atomic<int> g_ticks;           // ticks that have come and not been taken

void take_ticks()
{
    for (int n = g_ticks.exchange(0); n > 0; n--) {
        LenTest = true;
        g_wake = true;
        run();
    }
}

// The output's thread must not wait for the game's: with a packet in work the tick is left, and who holds the driver takes it after.
void take_ticks_if_free()
{
    while (g_ticks.load() > 0) {
        std::unique_lock<std::mutex> hold(g_lock, std::try_to_lock);
        if (!hold) return;
        take_ticks();
    }
}

} // namespace

bool sound_driver_on() { return g_on; }

void sound_driver_start()
{
    if (g_on) return;
#ifdef _WIN32
    // Windows' sleeps go by its tick, 15.6 ms unless asked; the game's frame waits and its loading loops (pcplatform.cpp, ps2.cpp) reckon with 1 ms.
    timeBeginPeriod(1);
#endif
    g_blocks[HEAP_END - 0x6000] = 0x6000;       // the stacks of the PS2 driver's first two threads
    g_on = true;
}

void sound_driver_call(u32 fno, u32 ee_send, u32 ssize, u32 ee_recv, u32 rsize)
{
    static u16 packet[4096];
    {
        std::lock_guard<std::mutex> hold(g_lock);
        const u32 words = std::min<u32>(ssize / 2, 4096);
        data_from_ee(packet, ee_send, words * 2);
        if (fno == 0) AdpcmSetParam(packet, words);
        g_wake = true;
        run();
        if (ee_recv) SOUND_TransferDataToEE(aret, ee_recv, std::min<u32>(rsize, sizeof aret));
    }
    take_ticks_if_free();
}

void sound_driver_data(u32 to, u32 ee_from, u32 size)
{
    to &= 0x1FFFFFFF;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        if (mem_holds(to, size)) data_from_ee(g_mem + to, ee_from, size);
        else fprintf(iop_log(), "sound driver: %u bytes for %06x do not fit its memory\n", size, to);
    }
    take_ticks_if_free();
}

void sound_driver_tick()
{
    if (!g_on) return;
    g_ticks++;
    take_ticks_if_free();
}
