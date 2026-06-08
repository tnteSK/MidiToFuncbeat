#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <commdlg.h>
#include <iostream>
#include <fstream>
#include <vector>
#include <cmath>
#include <string>
#include <algorithm>
#include <map>
#include <sstream>

using namespace std;
const int SAMPLE_RATE = 44100;

struct MidiNote {
    long long startSample;
    long long endSample;
    int midiNumber;
    int velocity;
    int channel;
};
string midiNoteToString(int midiNumber) {
    string notes[] = { "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-" };
    int octave = (midiNumber / 12) - 1;
    if (octave < 1) octave = 1;
    if (octave > 8) octave = 8;
    return notes[midiNumber % 12] + to_string(octave);

}
uint32_t readVLQ(FILE* f) {
    uint32_t value = 0; uint8_t byte;
    do {
        if (fread(&byte, 1, 1, f) != 1) break;
        value = (value << 7) | (byte & 0x7F);
    } while (byte & 0x80);
    return value;
}

uint32_t swap32(uint32_t n) { return ((n >> 24) & 0xff) | ((n << 8) & 0xff0000) | ((n >> 8) & 0xff00) | ((n << 24) & 0xff000000); }
uint16_t swap16(uint16_t n) { return (n >> 8) | (n << 8); }
wstring OpenMidiFileDialogW() {
    OPENFILENAMEW ofn;
    wchar_t szFile[260] = { 0 };
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = NULL;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = sizeof(szFile) / sizeof(wchar_t);
    ofn.lpstrFilter = L"MIDI Files (*.mid, *.midi)\0*.mid;*.midi\0All Files\0*.*\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrFileTitle = NULL;
    ofn.nMaxFileTitle = 0;
    ofn.lpstrInitialDir = NULL;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;

    if (GetOpenFileNameW(&ofn)) return wstring(ofn.lpstrFile);
    return L"";
}
wstring GetExeDirectory() {
    wchar_t buffer[MAX_PATH];
    GetModuleFileNameW(NULL, buffer, MAX_PATH);
    wstring path(buffer);
    size_t pos = path.find_last_of(L"\\/");
    if (pos != wstring::npos) {
        return path.substr(0, pos + 1);
    }
    return L"";
}

int main() {

    wstring midiPath = OpenMidiFileDialogW();
    if (midiPath.empty()) {
        wcerr << L"Файл не был выбран в диалоговом окне!" << endl;
        system("pause");
        return 1;
    }

    FILE* midi = _wfopen(midiPath.c_str(), L"rb");
    if (!midi) {
        wcerr << L"Ошибка открытия файла! Возможно, к нему нет доступа." << endl;
        system("pause");
        return 1;
    }
    fseek(midi, 12, SEEK_SET);
    uint16_t division;
    fread(&division, 2, 1, midi);
    division = swap16(division);

    char chunkId[4];
    vector<MidiNote> allNotes;
    long long firstNoteSample = -1;
    long long maxSample = 0;
    double currentBpm = 120.0;

    while (fread(chunkId, 4, 1, midi)) {
        uint32_t length;
        fread(&length, 4, 1, midi);
        length = swap32(length);

        long trackEndPos = ftell(midi) + length;

        if (string(chunkId, 4) == "MTrk") {
            uint32_t absTicks = 0;
            struct ActiveNoteInfo {
                long long startSample;
                int velocity;
                int channel;
            };
            map<int, ActiveNoteInfo> activeNotes;

            while (ftell(midi) < trackEndPos) {
                absTicks += readVLQ(midi);
                uint8_t status;
                if (fread(&status, 1, 1, midi) != 1) break;
                uint8_t channel = status & 0x0F;
                uint8_t msgType = status & 0xF0;

                if (status == 0xFF) {
                    uint8_t type; fread(&type, 1, 1, midi);
                    uint32_t len = readVLQ(midi);
                    if (type == 0x51 && len == 3) {
                        uint8_t m0, m1, m2;
                        fread(&m0, 1, 1, midi); fread(&m1, 1, 1, midi); fread(&m2, 1, 1, midi);
                        uint32_t microsecondsPerQuarter = (m0 << 16) | (m1 << 8) | m2;
                        currentBpm = 60000000.0 / microsecondsPerQuarter;
                    }
                    else {
                        fseek(midi, len, SEEK_CUR);
                    }
                }
                else if (msgType == 0x90) {
                    uint8_t note, vel;
                    fread(&note, 1, 1, midi); fread(&vel, 1, 1, midi);
                    double tToS = (60.0 / (currentBpm * division)) * SAMPLE_RATE;
                    long long samplePos = (long long)(absTicks * tToS);

                    if (vel > 0) {
                        if (firstNoteSample == -1) firstNoteSample = samplePos;
                        activeNotes[note] = { samplePos, vel, channel };
                    }
                    else {
                        if (activeNotes.find(note) != activeNotes.end()) {
                            auto info = activeNotes[note];
                            allNotes.push_back({ info.startSample, samplePos, note, info.velocity, info.channel });
                            activeNotes.erase(note);
                        }
                    }
                }
                else if ((status & 0xF0) == 0x80) {
                    uint8_t note, vel;
                    fread(&note, 1, 1, midi); fread(&vel, 1, 1, midi);
                    double tToS = (60.0 / (currentBpm * division)) * SAMPLE_RATE;
                    long long samplePos = (long long)(absTicks * tToS);

                    if (activeNotes.find(note) != activeNotes.end()) {
                        allNotes.push_back({ activeNotes[note].startSample, samplePos, note, activeNotes[note].velocity });
                        activeNotes.erase(note);
                    }
                }
                else if ((status & 0xF0) == 0xB0 || (status & 0xF0) == 0xE0) { fseek(midi, 2, SEEK_CUR); }
                else if ((status & 0xF0) == 0xC0 || (status & 0xF0) == 0xD0) { fseek(midi, 1, SEEK_CUR); }
            }
        }
        else {
            fseek(midi, length, SEEK_CUR);
        }
        fseek(midi, trackEndPos, SEEK_SET);
    }
    fclose(midi);

    if (allNotes.empty()) {
        system("pause");
        return 1;
    }
    for (auto& n : allNotes) {
        n.startSample -= firstNoteSample;
        n.endSample -= firstNoteSample;
        if (n.endSample > maxSample) maxSample = n.endSample;
    }
    double targetBpm = currentBpm;
    double beatDuration = 60.0 / (targetBpm * 4.0);
    long long stepSamples = (long long)(beatDuration * SAMPLE_RATE);
    if (stepSamples <= 0) stepSamples = 1000;

    int totalSteps = (int)(maxSample / stepSamples) + 1;
    vector<vector<string>> songGrid(totalSteps);
    for (const auto& n : allNotes) {
        int step = (int)(n.startSample / stepSamples);
        if (step >= totalSteps || step < 0) continue;

        string noteStr = midiNoteToString(n.midiNumber);

        double baseVol = n.velocity / 127.0;

        long long durationSamples = n.endSample - n.startSample;
        if (durationSamples <= 0) durationSamples = SAMPLE_RATE / 4;
        double durationSec = (double)durationSamples / SAMPLE_RATE;
        double decay = baseVol / (durationSec * SAMPLE_RATE);
        if (decay < 0.00001) decay = 0.00005;
        int instrType = 0;
        if (n.channel == 9) {
            if (n.midiNumber < 38) instrType = 2;
            else if (n.midiNumber < 42) instrType = 3;
            else instrType = 4;
        }
        else {
            if(n.midiNumber < 36) instrType = 1;
            else instrType = 0;
            instrType = 0;
        }

        stringstream ss;
        ss << "\"" << noteStr << " " << fixed << baseVol << " " << decay << " " << instrType << "\"";
        songGrid[step].push_back(ss.str());
    }
    wstring outPathW = GetExeDirectory() + L"sequencer_output.txt";
    ofstream jsFile(outPathW.c_str());

    if (!jsFile) {
        system("pause");
        return 1;
    }

    jsFile << "if (typeof voices === 'undefined') {\n"
        << "    globalThis.voices = [];\n"
        << "    globalThis.lastBeatIndex = -1;\n"
        << "    globalThis.MELODY_VOLUME = 0.8;\n"
        << "    globalThis.BASS_VOLUME   = 0.15;\n"
        << "    globalThis.DRUMS_VOLUME  = 0.80;\n"
        << "}\n\n";

    jsFile << "function tone(t, freq) { return Math.sin(2 * Math.PI * freq * t); }\n"
        << "function sawtooth(t, freq) { return 2 * (t * freq - Math.floor(t * freq + 0.5)); }\n"
        << "function noise() { return Math.random() * 2 - 1; }\n"
        << "function kick(t, freq) { return Math.sin(6.28 * 60 * t) * Math.exp(-t * 20); }\n"
        << "function snare(t, freq) { return noise() * Math.exp(-t * 50); }\n"
        << "function hihat(t, freq) { return noise() * Math.exp(-t * 100); }\n\n";

    jsFile << "const instrumentTypes = { 0: tone, 1: sawtooth, 2: kick, 3: snare, 4: hihat };\n\n";

    jsFile << "const baseFreqs = {\n"
        << "    \"C-\": 261.63, \"C#\": 277.18, \"D-\": 293.66, \"D#\": 311.13, \"E-\": 329.63,\n"
        << "    \"F-\": 349.23, \"F#\": 369.99, \"G-\": 392.00, \"G#\": 415.30, \"A-\": 440.00,\n"
        << "    \"A#\": 466.16, \"B-\": 493.88\n};\n\n";

    jsFile << "const freqMap = {};\n"
        << "for (let octave = 1; octave <= 8; octave++) {\n"
        << "    for (let note in baseFreqs) {\n"
        << "        freqMap[`${note}${octave}`] = baseFreqs[note] / Math.pow(2, 4 - octave);\n"
        << "    }\n"
        << "}\n\n";

    jsFile << "const bpm = " << targetBpm << ";\n"
        << "const beatDuration = 60 / (bpm * 4);\n";

    jsFile << "const song = [\n";
    for (int i = 0; i < totalSteps; ++i) {
        jsFile << "    [";
        for (size_t j = 0; j < songGrid[i].size(); ++j) {
            jsFile << songGrid[i][j];
            if (j < songGrid[i].size() - 1) jsFile << ", ";
        }
        jsFile << "],\n";
    }
    jsFile << "];\n\n";
    jsFile << R"endorstart(
function Moog(){
  var y1, y2, y3, y4, oldx, oldy1, oldy2, oldy3;

  y1 = y2 = y3 = y4 = oldx = oldy1 = oldy2 = oldy3 = 0;

  var p, k, t1, t2, r, x;

  return function(cutoff, res, input){
    cutoff = 2 * cutoff / sampleRate;
    p = cutoff * (1.8 - (0.8 * cutoff));
    k = 2 * Math.sin(cutoff * Math.PI * 0.5) - 1;
    t1 = (1 - p) * 1.386249;
    t2 = 12 + t1 * t1;
    r = res * (t2 + 6 * t1) / (t2 - 6 * t1);

    x = input - r * y4;
    y1 =  x * p + oldx  * p - k * y1;
    y2 = y1 * p + oldy1 * p - k * y2;
    y3 = y2 * p + oldy2 * p - k * y3;
    y4 = y3 * p + oldy3 * p - k * y4;
    y4 -= (y4 * y4 * y4) / 6;

    oldx = x; oldy1 = y1; oldy2 = y2; oldy3 = y3;

    return y4;
  };
}

const isMoog = false;
const sampleRate = 48000;
const moog = Moog();

return (t) => {
    let result = 0;
    const stepIndex = Math.floor(t / beatDuration) % song.length;

    if (stepIndex !== lastBeatIndex) {
        lastBeatIndex = stepIndex;
        if (song[stepIndex] && song[stepIndex].length > 0) {
            for (let note of song[stepIndex]) {
                const parts = note.split(' ');
                const freq = freqMap[parts[0]];
                if (freq) {
                    voices.push({
                        freq: freq,
                        vol: parseFloat(parts[1]),
                        decay: parseFloat(parts[2]),
                        instr: parseInt(parts[3])
                    });
                }
            }
        }
    }

    for (let i = voices.length - 1; i >= 0; i--) {
        let v = voices[i];
        let wave = instrumentTypes[v.instr] || tone;
        let trackVolume = (v.instr === 0) ? MELODY_VOLUME : DRUMS_VOLUME;
        if(v.instr === 1) trackVolume = BASS_VOLUME;

        let signal = wave(t, v.freq);
        if (isMoog && v.instr === 0) {
            signal = moog(800, 0.4, signal);
        }

        result += signal * v.vol * trackVolume;
        v.vol -= v.decay;
        if (v.vol <= 0) voices.splice(i, 1);
    }

    return voices.length > 0 ? (result / Math.sqrt(voices.length)) * 0.4 : 0;
};)endorstart";

    jsFile.close();
    return 0;
}
