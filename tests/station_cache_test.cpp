// station_cache_test - the shared station cache under contention and damage.
//
// StationCache.h only, in a private folder. Threads stand in for programs: both the
// Windows handle lock and flock belong to the open file, so two threads exclude each
// other exactly as two processes do.
#include "StationCache.h"
#include "private_temp.h"

#include <atomic>
#include <chrono>
#include <fstream>
#include <iterator>
#include <thread>

namespace fs = std::filesystem;
namespace sc = station_cache;
using sc::json;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::string slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), {} };
}
static void spit(const std::string& p, const std::string& s) { std::ofstream(p, std::ios::binary | std::ios::trunc) << s; }
static sc::Write add(const std::string& p, const std::string& key) {
    return sc::update(p, [&](json& r) { r[key] = { { "station_id", 1 } }; });
}
static int filesLike(const fs::path& dir, const std::string& part) {
    int n = 0;
    for (const auto& e : fs::directory_iterator(dir)) n += e.path().filename().string().find(part) != std::string::npos;
    return n;
}

int main() {
    PrivateTemp tmp;
    auto path = [&](const char* n) { return (tmp.dir / n).string(); };

    {   // new file, then a merge that keeps everything already there
        const std::string p = path("a.json");
        CHECK(add(p, "zc1") == sc::Write::Ok);
        CHECK(slurp(p).back() == '\n');
        CHECK(sc::update(p, [](json& r) { r["zc1"]["extra"] = "kept"; r["zc2"] = 2; }) == sc::Write::Ok);
        CHECK(add(p, "zc3") == sc::Write::Ok);
        const json r = json::parse(slurp(p));
        CHECK(r.size() == 3 && r["zc1"]["extra"] == "kept" && r["zc2"] == 2);
        CHECK(filesLike(tmp.dir, ".tmp") == 0);
    }
    {   // four writers and a reader: nothing lost, never half a file
        const std::string p = path("race.json");
        CHECK(add(p, "seed") == sc::Write::Ok);
        std::atomic<bool> stop{ false };
        std::atomic<int> bad{ 0 }, reads{ 0 }, failed{ 0 };
        std::thread reader([&] {
            while (!stop) {
                std::string t;
                if (sc::readBytes(p, t) == sc::Read::Failed) continue;   // replaced at this very moment
                ++reads;
                if (json::parse(t, nullptr, false).is_discarded()) ++bad;
                std::this_thread::yield();
            }
        });
        std::vector<std::thread> w;
        for (int id = 0; id < 4; ++id) w.emplace_back([&, id] {
            for (int i = 0; i < 50; ++i) {
                sc::Write r = sc::Write::Busy;
                for (int t = 0; t < 200 && r == sc::Write::Busy; ++t) r = add(p, std::to_string(id) + "-" + std::to_string(i));
                if (r != sc::Write::Ok) ++failed;
            }
        });
        for (auto& t : w) t.join();
        stop = true; reader.join();
        CHECK(failed == 0); CHECK(bad == 0); CHECK(reads > 20);
        CHECK(json::parse(slurp(p)).size() == 201);
    }
    {   // the lock is held elsewhere: give up quickly, change nothing, work afterwards
        const std::string p = path("busy.json");
        CHECK(add(p, "zc1") == sc::Write::Ok);
        const std::string before = slurp(p);
        {
            sc::Lock other(p); CHECK(other.held());
            const auto t0 = std::chrono::steady_clock::now();
            CHECK(add(p, "zc2") == sc::Write::Busy);
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            CHECK(ms >= 100 && ms < 1500);
        }
        CHECK(slurp(p) == before);
        CHECK(add(p, "zc2") == sc::Write::Ok);
    }
    {   // damaged files are kept, once each, before a new one is started
        const std::string p = path("bad.json");
        const std::string cut = "{\n  \"zc1\": { \"station_name\": \"My name\", \"name_so";
        spit(p, cut);
        CHECK(add(p, "zc2") == sc::Write::Ok);
        CHECK(slurp(p + ".damaged-1") == cut);
        CHECK(json::parse(slurp(p)).size() == 1);
        spit(p, cut);      CHECK(add(p, "zc2") == sc::Write::Ok); CHECK(!fs::exists(p + ".damaged-2"));
        spit(p, "[1,2]");  CHECK(add(p, "zc2") == sc::Write::Ok); CHECK(slurp(p + ".damaged-2") == "[1,2]");
        spit(p, "");       CHECK(add(p, "zc2") == sc::Write::Ok); CHECK(!fs::exists(p + ".damaged-3"));
    }
    {   // an old RE-MOCT writing in place is waited for, not mistaken for damage
        const std::string p = path("slow.json");
        spit(p, "{\"zc1\": 1");
        std::thread old([&] { port::sleepMs(45); std::ofstream(p, std::ios::app | std::ios::binary) << ", \"zc9\": 9}"; });
        CHECK(add(p, "zc2") == sc::Write::Ok);
        old.join();
        CHECK(json::parse(slurp(p)).size() == 3);
        CHECK(!fs::exists(p + ".damaged-1"));
    }
    {   // what a killed writer leaves behind does not get in the way
        const std::string p = path("left.json");
        CHECK(add(p, "zc1") == sc::Write::Ok);
        spit(p + ".lock", ""); spit(p + ".tmp0000dead", "{\"half");
        CHECK(add(p, "zc2") == sc::Write::Ok);
        CHECK(json::parse(slurp(p)).size() == 2);
    }
    {   // something that is not a file: no crash, no write
        const std::string p = path("folder.json");
        fs::create_directory(p);
        CHECK(add(p, "zc1") != sc::Write::Ok);
        CHECK(fs::is_directory(p));
    }
    if (!g_fail) std::printf("ALL PASS\n");
    return g_fail ? 1 : 0;
}
