// piper_cli: libpiper command-line frontend with the option names of the
// piper1-gpl Python CLI. Text from stdin (or after "--"), PCM16 mono WAV out.

#include <piper.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef __linux__
#include <sched.h>
#endif

#define PIPER_CLI_VERSION "2027.01.01.2"

static void usage(std::ostream &os) {
    os << "usage: piper [-h] [--version] -m MODEL [-c CONFIG] [-f OUTPUT_FILE] [-s SPEAKER]\n"
          "             [--length-scale X] [--noise-scale X] [--noise-w-scale X]\n"
          "             [--sentence-silence SEC] [--threads N] [--data-dir DIR]\n"
          "             [--espeak-data DIR] [-- TEXT]\n"
          "\n"
          "Text is read from stdin unless given after '--'.\n"
          "Output is 16-bit mono WAV; without -f it goes to stdout.\n"
          "\n"
          "  -m, --model            path to .onnx (or voice name, see --data-dir)\n"
          "  -c, --config           path to .onnx.json (default: MODEL.json)\n"
          "  -f, --output-file      output WAV file ('-' = stdout)\n"
          "  -s, --speaker          speaker id (multi-speaker models)\n"
          "  --length-scale         speech length, <1 faster, >1 slower\n"
          "  --noise-scale          generator noise\n"
          "  --noise-w-scale        phoneme width noise (alias: --noise-w)\n"
          "  --sentence-silence     seconds of silence between sentences\n"
          "  --threads              CPU threads for synthesis, 1-64\n"
          "                         (default 0: available CPUs, at most 4)\n"
          "  --data-dir             directory to look up voice names\n"
          "                         (default: $PIPER_VOICE_PATH)\n"
          "  --espeak-data          espeak-ng-data dir (default: $ESPEAK_DATA_PATH, then\n"
          "                         espeak-ng-data or ../share/espeak-ng-data next to\n"
          "                         the program)\n";
}

#ifdef _WIN32
static std::wstring widen(const std::string &s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

static std::string narrow(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string s(n - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}

static int statMode(const std::string &p) {
    struct _stat64 st;
    return _wstat64(widen(p).c_str(), &st) == 0 ? (int)st.st_mode : 0;
}

static FILE *openFile(const std::string &p, const char *mode) {
    return _wfopen(widen(p).c_str(), widen(mode).c_str());
}

static bool moveReplace(const std::string &from, const std::string &to) {
    return MoveFileExW(widen(from).c_str(), widen(to).c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

static void removeFile(const std::string &p) {
    _wremove(widen(p).c_str());
}

static std::string programPath() {
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
    if (n == 0 || n >= 32768) return std::string();
    return narrow(buf);
}
#else
static int statMode(const std::string &p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 ? (int)st.st_mode : 0;
}

static FILE *openFile(const std::string &p, const char *mode) {
    return std::fopen(p.c_str(), mode);
}

static bool moveReplace(const std::string &from, const std::string &to) {
    return std::rename(from.c_str(), to.c_str()) == 0;
}

static void removeFile(const std::string &p) {
    std::remove(p.c_str());
}

static std::string programPath() {
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return std::string();
    buf[n] = '\0';
    return std::string(buf);
}
#endif

static bool isFile(const std::string &p) {
    return !p.empty() && (statMode(p) & S_IFMT) == S_IFREG;
}

static bool isDir(const std::string &p) {
    return !p.empty() && (statMode(p) & S_IFMT) == S_IFDIR;
}

static std::string bundledEspeakData() {
    std::string exe = programPath();
    size_t slash = exe.find_last_of("/\\");
    if (slash == std::string::npos) return std::string();
    std::string dir = exe.substr(0, slash);
    if (isDir(dir + "/espeak-ng-data")) return dir + "/espeak-ng-data";
    std::string p = dir + "/../share/espeak-ng-data";
    return isDir(p) ? p : std::string();
}

static bool endsWith(const std::string &s, const std::string &suf) {
    return s.size() >= suf.size() && s.compare(s.size() - suf.size(), suf.size(), suf) == 0;
}

static std::string resolveModel(const std::string &model, const std::string &dataDir) {
    if (isFile(model)) return model;
    if (!endsWith(model, ".onnx") && isFile(model + ".onnx")) return model + ".onnx";
    if (!dataDir.empty() && model.find_first_of("/\\") == std::string::npos) {
        std::string name = endsWith(model, ".onnx") ? model.substr(0, model.size() - 5) : model;
        const std::string cands[] = {
            dataDir + "/" + name + ".onnx",
            dataDir + "/" + name + "/" + name + ".onnx",
        };
        for (const auto &c : cands) {
            if (isFile(c)) return c;
        }
    }
    return std::string();
}

static bool parseFloat(const char *s, float &out) {
    char *end = nullptr;
    float v = std::strtof(s, &end);
    if (end == s || *end != '\0' || !std::isfinite(v)) return false;
    out = v;
    return true;
}

static bool parseInt(const char *s, int min, int max, int &out) {
    char *end = nullptr;
    long v = std::strtol(s, &end, 10);
    if (end == s || *end != '\0' || v < min || v > max) return false;
    out = (int)v;
    return true;
}

// CPUs this process may run on: Android keeps background apps on a part of them,
// and more threads than CPUs make ONNX Runtime much slower.
static int defaultThreads() {
    int n = 0;
#ifdef __linux__
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) == 0) n = CPU_COUNT(&set);
#endif
    if (n <= 0) n = (int)std::thread::hardware_concurrency();
    return n < 1 ? 1 : (n > 4 ? 4 : n);
}

static void put16(std::string &b, uint16_t v) {
    b.push_back((char)(v & 0xff));
    b.push_back((char)((v >> 8) & 0xff));
}

static void put32(std::string &b, uint32_t v) {
    put16(b, (uint16_t)(v & 0xffff));
    put16(b, (uint16_t)(v >> 16));
}

static bool writeWav(FILE *f, const std::vector<int16_t> &pcm, int rate) {
    uint32_t dataBytes = (uint32_t)(pcm.size() * sizeof(int16_t));
    std::string h;
    h.append("RIFF");
    put32(h, 36 + dataBytes);
    h.append("WAVEfmt ");
    put32(h, 16);
    put16(h, 1);
    put16(h, 1);
    put32(h, (uint32_t)rate);
    put32(h, (uint32_t)rate * 2);
    put16(h, 2);
    put16(h, 16);
    h.append("data");
    put32(h, dataBytes);
    if (fwrite(h.data(), 1, h.size(), f) != h.size()) return false;
    if (!pcm.empty() && fwrite(pcm.data(), sizeof(int16_t), pcm.size(), f) != pcm.size()) return false;
    return fflush(f) == 0;
}

static int run(std::vector<std::string> &args) {
    std::string model, config, outFile, text, dataDir, espeak;
    bool haveText = false;
    bool setLen = false, setNoise = false, setNoiseW = false, setSpeaker = false;
    float lengthScale = 1.0f, noiseScale = 0.667f, noiseW = 0.8f, silence = 0.0f;
    int speaker = 0, threads = 0;
    size_t argc = args.size();

    if (const char *e = std::getenv("PIPER_VOICE_PATH")) dataDir = e;
    if (const char *e = std::getenv("ESPEAK_DATA_PATH")) espeak = e;

    for (size_t i = 1; i < argc; ++i) {
        std::string a = args[i];
        std::string val;
        bool inlineVal = false;
        if (a.rfind("--", 0) == 0 && a.size() > 2) {
            size_t eq = a.find('=');
            if (eq != std::string::npos) {
                val = a.substr(eq + 1);
                a = a.substr(0, eq);
                inlineVal = true;
            }
            for (size_t k = 2; k < a.size(); ++k) if (a[k] == '_') a[k] = '-';
        }
        auto next = [&](std::string &dst) -> bool {
            if (inlineVal) { dst = val; return true; }
            if (i + 1 >= argc) return false;
            dst = args[++i];
            return true;
        };
        std::string v;

        if (a == "-h" || a == "--help") {
            usage(std::cout);
            return 0;
        } else if (a == "--version") {
            std::cout << "piper_cli " PIPER_CLI_VERSION " (libpiper " << piper_version() << ")\n";
            return 0;
        } else if (a == "--") {
            std::string t;
            for (size_t k = i + 1; k < argc; ++k) {
                if (!t.empty()) t += ' ';
                t += args[k];
            }
            text = t;
            haveText = true;
            break;
        } else if (a == "-m" || a == "--model") {
            if (!next(model)) goto missing;
        } else if (a == "-c" || a == "--config") {
            if (!next(config)) goto missing;
        } else if (a == "-f" || a == "--output-file") {
            if (!next(outFile)) goto missing;
        } else if (a == "--data-dir") {
            if (!next(dataDir)) goto missing;
        } else if (a == "--espeak-data") {
            if (!next(espeak)) goto missing;
        } else if (a == "-s" || a == "--speaker") {
            if (!next(v)) goto missing;
            speaker = std::atoi(v.c_str());
            setSpeaker = true;
        } else if (a == "--threads") {
            if (!next(v) || !parseInt(v.c_str(), 0, 64, threads)) goto badval;
        } else if (a == "--length-scale") {
            if (!next(v) || !parseFloat(v.c_str(), lengthScale) || lengthScale <= 0) goto badval;
            setLen = true;
        } else if (a == "--noise-scale") {
            if (!next(v) || !parseFloat(v.c_str(), noiseScale) || noiseScale < 0) goto badval;
            setNoise = true;
        } else if (a == "--noise-w" || a == "--noise-w-scale") {
            if (!next(v) || !parseFloat(v.c_str(), noiseW) || noiseW < 0) goto badval;
            setNoiseW = true;
        } else if (a == "--sentence-silence") {
            if (!next(v) || !parseFloat(v.c_str(), silence) || silence < 0 || silence > 10) goto badval;
        } else {
            std::cerr << "piper: unknown argument: " << args[i] << "\n";
            usage(std::cerr);
            return 2;
        }
        continue;
    missing:
        std::cerr << "piper: missing value for " << a << "\n";
        return 2;
    badval:
        std::cerr << "piper: bad value for " << a << "\n";
        return 2;
    }

    if (model.empty()) {
        std::cerr << "piper: --model is required\n";
        usage(std::cerr);
        return 2;
    }
    if (espeak.empty()) espeak = bundledEspeakData();
    if (espeak.empty()) {
        std::cerr << "piper: espeak-ng-data not found, use --espeak-data\n";
        return 1;
    }
    std::string modelPath = resolveModel(model, dataDir);
    if (modelPath.empty()) {
        std::cerr << "piper: model not found: " << model << "\n";
        return 1;
    }
    if (config.empty()) config = modelPath + ".json";
    if (!isFile(config)) {
        std::cerr << "piper: config not found: " << config << "\n";
        return 1;
    }

    if (!haveText) {
        text.assign(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
    }
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) {
        std::cerr << "piper: empty input\n";
        return 1;
    }

    piper_create_options create;
    piper_init_create_options(&create);
    create.model_path = modelPath.c_str();
    create.config_path = config.c_str();
    create.espeak_data_path = espeak.c_str();
    create.intra_op_threads = threads > 0 ? threads : defaultThreads();
    piper_synthesizer *synth = piper_create_with_options(&create);
    if (!synth) {
        std::cerr << "piper: failed to load model or espeak-ng-data (" << espeak << ")\n";
        return 1;
    }

    piper_synthesize_options opt = piper_default_synthesize_options(synth);
    if (setLen) opt.length_scale = lengthScale;
    if (setNoise) opt.noise_scale = noiseScale;
    if (setNoiseW) opt.noise_w_scale = noiseW;
    if (setSpeaker) opt.speaker_id = speaker;

    if (piper_synthesize_start(synth, text.c_str(), &opt) != PIPER_OK) {
        std::cerr << "piper: synthesis start failed\n";
        piper_free(synth);
        return 1;
    }

    std::vector<int16_t> pcm;
    int rate = 0;
    bool haveAudio = false;
    piper_audio_chunk chunk;
    for (;;) {
        std::memset(&chunk, 0, sizeof(chunk));
        int rc = piper_synthesize_next(synth, &chunk);
        if (rc != PIPER_OK && rc != PIPER_DONE) {
            std::cerr << "piper: synthesis failed (" << rc << ")\n";
            piper_free(synth);
            return 1;
        }
        if (chunk.samples && chunk.num_samples > 0) {
            if (chunk.sample_rate > 0) rate = chunk.sample_rate;
            // One chunk per sentence.
            if (haveAudio && silence > 0 && rate > 0) {
                pcm.insert(pcm.end(), (size_t)std::lround(silence * rate), (int16_t)0);
            }
            pcm.reserve(pcm.size() + chunk.num_samples);
            for (size_t k = 0; k < chunk.num_samples; ++k) {
                float s = chunk.samples[k];
                if (!(s == s)) s = 0.0f;
                if (s > 1.0f) s = 1.0f;
                if (s < -1.0f) s = -1.0f;
                pcm.push_back((int16_t)std::lround(s * 32767.0f));
            }
            haveAudio = true;
        }
        if (rc == PIPER_DONE || chunk.is_last) break;
    }
    piper_free(synth);

    if (!haveAudio || rate <= 0) {
        std::cerr << "piper: no audio produced\n";
        return 1;
    }

    if (outFile.empty() || outFile == "-") {
        return writeWav(stdout, pcm, rate) ? 0 : 1;
    }
    // Callers check only that the file exists: never leave a partial WAV.
    std::string tmp = outFile + ".part";
    FILE *f = openFile(tmp, "wb");
    if (!f) {
        std::cerr << "piper: cannot open " << tmp << "\n";
        return 1;
    }
    bool ok = writeWav(f, pcm, rate);
    ok = (std::fclose(f) == 0) && ok;
    if (!ok || !moveReplace(tmp, outFile)) {
        removeFile(tmp);
        std::cerr << "piper: cannot write " << outFile << "\n";
        return 1;
    }
    return 0;
}

#ifdef _WIN32
int wmain(int argc, wchar_t *argv[]) {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i) args.push_back(narrow(argv[i]));
    return run(args);
}
#else
int main(int argc, char *argv[]) {
    std::vector<std::string> args(argv, argv + argc);
    return run(args);
}
#endif
