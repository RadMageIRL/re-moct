// tls_chain_test: incomplete certificate chains (Linux). A small PKI is made here at run time, with
// a TLS server that sends whatever a case asks for and a web server for the issuers. Everything goes
// through the player's own HTTP code. Most cases are wrong on purpose and must stay refused.
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "StreamSource.h"
#include "core/IHttp.h"
#include "TlsChain.h"
#include "private_temp.h"
#include "audio_fixtures.h"
#include <arpa/inet.h>
#include <atomic>
#include <clocale>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <dlfcn.h>
#include <filesystem>
#include <list>
#include <map>
#include <netdb.h>
#include <poll.h>
#include <random>
#include <set>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <utility>
using namespace std; using C = chrono::steady_clock; using tlschain::Cert; using tlschain::share; using tlschain::kept; using Chain = tlschain::Report::Chain; using F = core::CertFault;
static int bad = 0, good = 0;
static void ok(bool b, const string& s) { if (b) ++good; else ++bad; if (!b || getenv("VERBOSE")) printf("%s %s\n", b ? "ok  " : "FAIL", s.c_str()); }
static long since(C::time_point t) { return (long)chrono::duration_cast<chrono::milliseconds>(C::now() - t).count(); }

// ── certificates ──
struct Key { EVP_PKEY* k; explicit Key(EVP_PKEY* p) : k(p) {} ~Key() { EVP_PKEY_free(k); } }; using KeyP = shared_ptr<Key>;
struct Ent { shared_ptr<X509> x; KeyP k; };
static KeyP ec() { return make_shared<Key>(EVP_EC_gen("P-256")); }
struct Opt { const char* cn = nullptr; bool ca = true; long from = -3600, to = 86400 * 30; bool ids = true; KeyP key; vector<string> aia; vector<pair<int, string>> ext; const char* basic = nullptr; string san; };
static int g_port = 0;                                       // of the web server with the issuers
static string at(const string& n) { return "http://localhost:" + to_string(g_port) + "/" + n; }
static Ent make(const string& name, const Ent* ca, Opt o = {}) {
    static long serial = 1; Ent e; e.k = o.key ? o.key : ec(); X509* x = X509_new(); e.x = shared_ptr<X509>(x, X509_free); X509_set_version(x, 2); ASN1_INTEGER_set(X509_get_serialNumber(x), serial++);
    X509_gmtime_adj(X509_getm_notBefore(x), o.from); X509_gmtime_adj(X509_getm_notAfter(x), o.to); X509_set_pubkey(x, e.k->k);
    X509_NAME* cn = X509_NAME_new(); X509_NAME_add_entry_by_txt(cn, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(o.cn ? o.cn : name.c_str()), -1, -1, 0); X509_set_subject_name(x, cn); X509_set_issuer_name(x, ca ? X509_get_subject_name(ca->x.get()) : cn); X509_NAME_free(cn);   // OpenSSL 4 gives the name of a certificate as const
    X509V3_CTX v; X509V3_set_ctx(&v, ca ? ca->x.get() : x, x, nullptr, nullptr, 0);
    auto ext = [&](int nid, const string& t) { X509_EXTENSION* z = X509V3_EXT_conf_nid(nullptr, &v, nid, t.c_str()); if (!z) { printf("extension %s\n", t.c_str()); abort(); } X509_add_ext(x, z, -1); X509_EXTENSION_free(z); };
    ext(NID_basic_constraints, o.basic ? o.basic : o.ca ? "critical,CA:TRUE" : "critical,CA:FALSE"); ext(NID_key_usage, o.ca ? "critical,keyCertSign,cRLSign" : "critical,digitalSignature");
    if (!o.ca) ext(NID_ext_key_usage, "serverAuth"); if (o.ids) { ext(NID_subject_key_identifier, "hash"); if (ca) ext(NID_authority_key_identifier, "keyid"); }
    if (!o.san.empty()) ext(NID_subject_alt_name, o.san); if (!o.aia.empty()) { string t; for (auto& u : o.aia) t += (t.empty() ? "caIssuers;URI:" : ",caIssuers;URI:") + u; ext(NID_info_access, t); }
    for (auto& [n, t] : o.ext) ext(n, t); X509_sign(x, ca ? ca->k->k : e.k->k, EVP_sha256()); return e;
}
static string der(const Ent& e) { unsigned char* p = nullptr; const int n = i2d_X509(e.x.get(), &p); string s(reinterpret_cast<char*>(p), (size_t)n); OPENSSL_free(p); return s; }

// ── the two servers, one thread for each connection ──
struct Listener {
    int fd = -1, port = 0; atomic<bool> quit{false}; thread th; mutex m; list<pair<thread, shared_ptr<atomic<bool>>>> work; set<int> open; size_t most = 0;
    Listener() { fd = ::socket(AF_INET, SOCK_STREAM, 0); int one = 1; setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); ::bind(fd, (sockaddr*)&a, sizeof a); ::listen(fd, 64); socklen_t n = sizeof a; getsockname(fd, (sockaddr*)&a, &n); port = ntohs(a.sin_port); }
    void start(function<void(int)> f) { th = thread([this, f] { while (!quit) { const int c = ::accept(fd, nullptr, nullptr); if (c < 0) break; lock_guard<mutex> l(m); open.insert(c); most = std::max(most, open.size()); reap(); auto over = make_shared<atomic<bool>>(false); work.emplace_back(thread([this, f, c, over] { f(c); lock_guard<mutex> l2(m); open.erase(c); ::shutdown(c, SHUT_RDWR); ::close(c); *over = true; }), over); } }); }
    size_t together() { lock_guard<mutex> l(m); return std::exchange(most, open.size()); }   // the most connections open at one time since the last call
    // Joined as soon as they are over, not all at the end: a thread that is not joined keeps its stack, and a 32-bit system has room for about 500.
    void reap() { for (auto i = work.begin(); i != work.end();) if (*i->second) { i->first.join(); i = work.erase(i); } else ++i; }
    void stop() { quit = true; ::shutdown(fd, SHUT_RDWR); ::close(fd); if (th.joinable()) th.join(); { lock_guard<mutex> l(m); for (int c : open) ::shutdown(c, SHUT_RDWR); } for (auto& t : work) t.first.join(); work.clear(); }
};
static bool put(int c, const string& s) { size_t i = 0; while (i < s.size()) { const ssize_t n = ::send(c, s.data() + i, s.size() - i, MSG_NOSIGNAL); if (n <= 0) return false; i += (size_t)n; } return true; }
static string head(int code, size_t n, const string& more = "") { return "HTTP/1.1 " + to_string(code) + " X\r\nConnection: close\r\n" + more + (n == size_t(-1) ? "" : "Content-Length: " + to_string(n) + "\r\n") + "\r\n"; }
struct Issuers : Listener {
    mutex d; map<string, string> files; vector<string> asked, whole; atomic<int> delay{0};
    int count(const string& n = "") { lock_guard<mutex> l(d); return (int)std::count_if(asked.begin(), asked.end(), [&](const string& a) { return n.empty() || a == n; }); }
    void set(const string& n, const string& b) { lock_guard<mutex> l(d); files[n] = b; }
    void serve(int c) {
        string q; char b[2048]; while (q.find("\r\n\r\n") == string::npos) { const ssize_t n = ::recv(c, b, sizeof b, 0); if (n <= 0) return; q.append(b, (size_t)n); }
        const size_t s = q.find(" /"); string n = q.substr(s + 2, q.find(' ', s + 2) - s - 2), body, i1; { lock_guard<mutex> l(d); asked.push_back(n); whole.push_back(q); if (files.count(n)) body = files[n]; i1 = files["i1.der"]; }
        for (int i = 0; i < delay && !quit; i += 20) this_thread::sleep_for(20ms);
        if (n.rfind("silent", 0) == 0) { for (int i = 0; i < 1000 && !quit; ++i) this_thread::sleep_for(20ms); return; }
        if (n == "redirect") { put(c, head(302, 0, "Location: " + at("i1.der") + "\r\n")); return; }
        if (n == "redirectlocal") { put(c, head(302, 0, "Location: http://127.0.0.2:" + to_string(port) + "/i1.der\r\n")); return; }
        if (n == "errorpage") { put(c, head(404, i1.size()) + i1); return; }
        if (n == "short") { put(c, head(200, i1.size()) + i1.substr(0, i1.size() / 2)); return; }          // breaks off, and says so
        if (n == "cut") { put(c, head(200, size_t(-1)) + i1.substr(0, i1.size() / 2)); return; }           // breaks off, nobody can tell
        if (n == "endless" || n == "slow") { put(c, head(200, size_t(-1))); for (int i = 0; i < 4000 && !quit; ++i) { if (!put(c, n == "slow" ? "0" : string(4096, '0'))) return; this_thread::sleep_for(n == "slow" ? 200ms : 1ms); } return; }
        put(c, body.empty() && n != "empty" ? head(404, 2) + "no" : head(200, body.size()) + body);
    }
};
struct Site : Listener {
    struct Ctx { SSL_CTX* c = nullptr; }; map<string, Ctx> of; mutex d; vector<string> hello, asked; string mp3;
    int count(vector<string>& v, const string& n) { lock_guard<mutex> l(d); return (int)std::count(v.begin(), v.end(), n); }
    void add(const string& n, const Ent& leaf, const vector<Ent>& send, bool tls12 = false) {
        SSL_CTX* c = SSL_CTX_new(TLS_server_method()); SSL_CTX_set_security_level(c, 0); if (tls12) SSL_CTX_set_max_proto_version(c, TLS1_2_VERSION); SSL_CTX_use_certificate(c, leaf.x.get()); SSL_CTX_use_PrivateKey(c, leaf.k->k);
        for (auto& s : send) SSL_CTX_add1_chain_cert(c, s.x.get()); SSL_CTX_set_mode(c, SSL_MODE_AUTO_RETRY); SSL_CTX_set_num_tickets(c, 0); SSL_CTX_set_mode(c, SSL_MODE_NO_AUTO_CHAIN); of[n].c = c;
    }
    ~Site() { for (auto& [n, x] : of) SSL_CTX_free(x.c); }
    static int sni(SSL* s, int*, void* me) { auto* t = static_cast<Site*>(me); const char* h = SSL_get_servername(s, TLSEXT_NAMETYPE_host_name); const string n = h ? string(h).substr(0, string(h).find('.')) : ""; { lock_guard<mutex> l(t->d); t->hello.push_back(n); } auto i = t->of.find(n); if (i != t->of.end()) SSL_set_SSL_CTX(s, i->second.c); return SSL_TLSEXT_ERR_OK; }
    void serve(int c) {
        SSL_CTX* base = of["complete"].c; SSL* s = nullptr; { lock_guard<mutex> l(d); SSL_CTX_set_tlsext_servername_callback(base, sni); SSL_CTX_set_tlsext_servername_arg(base, this); s = SSL_new(base); } SSL_set_fd(s, c); timeval tv{20, 0}; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        if (SSL_accept(s) == 1) {
            string q; char b[2048]; while (q.find("\r\n\r\n") == string::npos && q != "again\n") { const int n = SSL_read(s, b, sizeof b); if (n <= 0) break; q.append(b, (size_t)n); }
            auto w = [&](const string& t) { return SSL_write(s, t.data(), (int)t.size()) > 0; };
            if (q == "again\n") {                            // a second, full handshake on the same connection, TLS 1.2
                SSL_set_options(s, SSL_OP_NO_SESSION_RESUMPTION_ON_RENEGOTIATION); SSL_renegotiate(s); SSL_do_handshake(s); const int r = SSL_read(s, b, sizeof b); w("x"); lock_guard<mutex> l(d); asked.push_back(string("again ") + (SSL_get_state(s) == TLS_ST_OK && !SSL_renegotiate_pending(s) && SSL_num_renegotiations(s) == 1 && r > 0 ? "done" : "failed"));
            } else if (!q.empty()) {
                const string m = q.substr(0, q.find(' ')), p = q.substr(m.size() + 1, q.find(' ', m.size() + 1) - m.size() - 1), host = string(SSL_get_servername(s, TLSEXT_NAMETYPE_host_name) ? SSL_get_servername(s, TLSEXT_NAMETYPE_host_name) : ""); { lock_guard<mutex> l(d); asked.push_back(m + " " + host.substr(0, host.find('.')) + p); }
                if (p.rfind("/to/", 0) == 0) { const size_t e = p.find('/', 4); w(head(307, 0, "Location: https://" + p.substr(4, e == string::npos ? e : e - 4) + ".localhost:" + to_string(port) + (e == string::npos ? "/" : p.substr(e)) + "\r\n")); }
                else if (p == "/live") { w("HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\n\r\n"); while (!quit && w(mp3)) this_thread::sleep_for(20ms); }
                else if (p == "/i.m3u8") { const string l = "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:2,\na.mp3\n#EXTINF:2,\nb.mp3\n#EXT-X-ENDLIST\n"; w(head(200, l.size()) + l); }
                else if (p == "/a.mp3" || p == "/b.mp3") w(head(200, mp3.size()) + mp3);
                else w(head(200, 5) + "hello");
            }
            SSL_shutdown(s);
        }
        SSL_free(s);
    }
};

// A DNS that never answers for *.hang, for libcurl in this program.
static mutex g_dns_m; static condition_variable g_dns; static bool g_dns_free = false; static atomic<int> g_dns_asked{0};
extern "C" int getaddrinfo(const char* n, const char* s, const addrinfo* h, addrinfo** r) {
    if (n && string(n).ends_with(".hang")) { ++g_dns_asked; unique_lock<mutex> l(g_dns_m); g_dns.wait_for(l, 30s, [] { return g_dns_free; }); return EAI_NONAME; }
    static const auto real = reinterpret_cast<int (*)(const char*, const char*, const addrinfo*, addrinfo**)>(dlsym(RTLD_NEXT, "getaddrinfo")); return real(n, s, h, r);
}
// Destroyed after everything that was made later: a thread that is still busy when the program ends.
struct Linger { ~Linger() { this_thread::sleep_for(150ms); } }; static Linger g_linger;

struct Case { string name; bool want; int asks; Chain chain; F fault; vector<string> also; string why; bool known = false; };

int main() {
    PrivateTemp tmp; setvbuf(stdout, nullptr, _IOLBF, 0); signal(SIGPIPE, SIG_IGN); for (const char* p : {"http_proxy", "https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY"}) unsetenv(p);
    setlocale(LC_CTYPE, "C.UTF-8");                          // libcurl reads names that are not ASCII with it, the player sets the one of the user
    curl_global_init(CURL_GLOBAL_DEFAULT); auto& H = tlschain::hooks(); static vector<string> said; static mutex said_m; auto say = +[](const string& s) { lock_guard<mutex> l(said_m); said.push_back(s); };
    ok(tlschain::usable(), "libcurl uses the OpenSSL of this program"); if (bad) { printf("%s\n", curl_version()); return 1; }
    Issuers I; g_port = I.port; Site S; S.mp3 = [] { const auto b = fx::mp3(fx::sine(2, 44100, 2, 440), 44100, 2); return string(b.begin(), b.end()); }(); const string P = ".localhost:" + to_string(S.port) + "/";

    // ── the PKI ──
    map<string, Ent> E; auto ca = [&](const string& n, const string& by, Opt o = {}) { E[n] = make(n, by.empty() ? nullptr : &E.at(by), o); I.files[n + ".der"] = der(E[n]); };
    ca("root", ""); for (int i = 1; i <= 5; ++i) { Opt o; const string by = i == 1 ? "root" : "i" + to_string(i - 1); o.aia = {at(by + ".der")}; ca("i" + to_string(i), by, o); }
    vector<Case> K; auto add = [&](Case c, const string& by, vector<string> aia, vector<string> send = {}, Opt o = {}) { o.ca = false; o.aia = move(aia); if (o.san.empty()) o.san = "DNS:" + c.name + ".localhost"; const Ent leaf = make(c.name, by.empty() ? nullptr : &E.at(by), o); E["leaf-" + c.name] = leaf; vector<Ent> s; for (auto& n : send) s.push_back(E.at(n)); S.add(c.name, leaf, s); K.push_back(move(c)); };
    const auto UN = Chain::Unresolved, RE = Chain::Refused, CO = Chain::Completed, AS = Chain::AsSent; const string i1 = at("i1.der"), i2 = at("i2.der");
    add({"complete", true, 0, AS, F::None, {}, "nothing missing"}, "i1", {i1}, {"i1"});
    add({"missing", true, 1, CO, F::None, {}, "one missing"}, "i1", {i1});
    add({"missing2", true, 2, CO, F::None, {}, "two missing"}, "i2", {i2});
    add({"gap", true, 2, CO, F::None, {}, "the upper two missing"}, "i3", {at("i3.der")}, {"i3"});
    add({"wrongorder", true, 2, CO, F::None, {}, "sends root and leaf only"}, "i2", {i2}, {"root"});
    add({"deep", false, 4, UN, F::Issuer, {}, "five missing, more than four requests", true}, "i5", {at("i5.der")});
    Opt old; old.from = -86400 * 90; old.to = -86400; Opt early; early.from = 86400; Opt other; other.san = "DNS:other.localhost";
    add({"expired", false, 0, RE, F::Date, {}, "leaf expired"}, "i1", {i1}, {}, old); add({"expired2", false, 0, AS, F::Date, {}, "leaf expired, nothing missing"}, "i1", {i1}, {"i1"}, old); add({"expired3", false, 0, RE, F::Date, {}, "leaf expired, one of two missing"}, "i2", {i2}, {"i2"}, old);
    add({"early", false, 0, RE, F::Date, {}, "leaf not valid yet"}, "i1", {i1}, {}, early); add({"wrongname", false, 0, RE, F::Name, {}, "leaf for another name"}, "i1", {i1}, {}, other); add({"wrongname2", false, 0, AS, F::Name, {}, "the same with a whole chain"}, "i1", {i1}, {"i1"}, other);
    ca("iold", "root", old); add({"oldissuer", false, 1, UN, F::Issuer, {}, "issuer expired"}, "iold", {at("iold.der")}); add({"oldissuer2", false, 0, AS, F::Date, {}, "issuer expired, and sent"}, "iold", {at("iold.der")}, {"iold"});
    ca("uroot", ""); { Opt o; o.aia = {at("uroot.der")}; ca("ui", "uroot", o); } add({"unknownroot", false, 2, RE, F::Untrusted, {}, "ends at a root that nobody trusts"}, "ui", {at("ui.der")}); add({"sentunknown", false, 1, RE, F::Untrusted, {}, "issuer sent, unknown root not"}, "ui", {at("ui.der")}, {"ui"}); add({"sentroot", false, 0, AS, F::Untrusted, {}, "issuer and unknown root sent"}, "ui", {at("ui.der")}, {"ui", "uroot"});
    add({"selfsigned", false, 0, AS, F::Untrusted, {}, "signed by itself"}, "", {i1});
    { Opt o; o.cn = "i1"; ca("fake", "uroot", o); } add({"forged", false, 1, UN, F::Issuer, {}, "issuer with the right name and another key", true}, "i1", {at("fake.der")});
    { Opt o; o.basic = "critical,CA:FALSE"; ca("noca", "root", o); } add({"notaca", false, 1, UN, F::Issuer, {}, "issuer is no CA"}, "noca", {at("noca.der")});
    { Opt o; o.basic = "critical,CA:TRUE,pathlen:0"; ca("plen", "root", o); Opt u; u.aia = {at("plen.der")}; ca("under", "plen", u); } add({"pathlen", false, 2, RE, F::Other, {}, "path length exceeded"}, "under", {at("under.der")});
    { Opt o; o.ext = {{NID_name_constraints, "critical,permitted;DNS:example.org"}}; ca("nc", "root", o); } add({"nameconstraint", false, 1, RE, F::Other, {}, "issuer may not sign this name"}, "nc", {at("nc.der")});
    { Opt o; o.ext = {{NID_ext_key_usage, "codeSigning"}}; ca("code", "root", o); } add({"purpose", false, 1, RE, F::Other, {}, "issuer only for signing programs"}, "code", {at("code.der")});
    { static const int nid = OBJ_create("1.2.3.4", "fxcrit", "fxcrit"); X509V3_EXT_add_alias(nid, NID_netscape_comment); Opt o; o.ext = {{nid, "critical,x"}}; ca("crit", "root", o); } add({"critical", false, 1, RE, F::Other, {}, "issuer with an unknown critical extension"}, "crit", {at("crit.der")});
    { Opt o; o.key = make_shared<Key>(EVP_RSA_gen(768)); ca("weak", "root", o); } add({"weakkey", false, 1, RE, F::Other, {}, "issuer with a key of 768 bits"}, "weak", {at("weak.der")});
    { Ent a = make("ca-a", nullptr), b = make("ca-b", nullptr); Opt o; o.cn = "ca-a"; o.key = a.k; o.aia = {at("x-b.der")}; E["x-a"] = make("x-a", &b, o); o.cn = "ca-b"; o.key = b.k; o.aia = {at("x-a.der")}; E["x-b"] = make("x-b", &a, o); for (const char* n : {"x-a", "x-b"}) I.files[string(n) + ".der"] = der(E[n]); } add({"circle", false, 3, UN, F::Issuer, {}, "two CAs that sign each other"}, "x-a", {at("x-a.der")});
    { STACK_OF(X509)* st = sk_X509_new_null(); for (const char* n : {"i1", "i2"}) sk_X509_push(st, E[n].x.get()); PKCS7* p = PKCS7_new(); PKCS7_set_type(p, NID_pkcs7_signed); PKCS7_content_new(p, NID_pkcs7_data); for (const char* n : {"i1", "i2"}) PKCS7_add_certificate(p, E[n].x.get()); unsigned char* o = nullptr; const int n = i2d_PKCS7(p, &o); I.files["bundle.p7c"] = string(reinterpret_cast<char*>(o), (size_t)n); OPENSSL_free(o); PKCS7_free(p); sk_X509_free(st); } add({"p7", true, 2, CO, F::None, {}, "a PKCS#7 bundle"}, "i2", {at("bundle.p7c")});
    add({"second", true, 2, CO, F::None, {}, "the first address is dead"}, "i1", {at("404.der"), i1}); { vector<string> m; for (int i = 0; i < 60; ++i) m.push_back(at("404-" + to_string(i) + ".der")); m.push_back(i1); add({"many", false, 2, UN, F::Issuer, {}, "60 dead addresses", true}, "i1", m); }
    { mt19937 g(3); string s; for (int i = 0; i < 900; ++i) s += (char)g(); I.files["garbage"] = s; I.files["big"] = I.files["i1.der"] + string(200000, '\0'); I.files["trailing"] = I.files["i1.der"] + "x"; BIO* b = BIO_new(BIO_s_mem()); PEM_write_bio_X509(b, E["i1"].x.get()); char* d; const long n = BIO_get_mem_data(b, &d); I.files["pem"] = string(d, (size_t)n); BIO_free(b); }
    struct A { const char* n; string u; int asks; }; const string sp = to_string(I.port), op = to_string(I.port == 65535 ? 1 : I.port + 1);
    for (const A& a : {A{"garbage", at("garbage"), 1}, A{"empty", at("empty"), 1}, A{"big", at("big"), 1}, A{"endless", at("endless"), 1}, A{"slow", at("slow"), 1}, A{"silent", at("silent"), 1}, A{"redirect", at("redirect"), 1}, A{"redirectlocal", at("redirectlocal"), 1}, A{"http404", at("404.der"), 1}, A{"short", at("short"), 1}, A{"cut", at("cut"), 1}, A{"otherport", "http://localhost:" + op + "/i1.der", 0}, A{"https", "https://localhost:" + sp + "/i1.der", 0}, A{"file", "file:///etc/hostname", 0}, A{"ldap", "ldap://localhost:" + sp + "/i1.der", 0}, A{"ftp", "ftp://localhost:" + sp + "/i1.der", 0}, A{"login", "http://user:pass@localhost:" + sp + "/i1.der", 0}, A{"longurl", i1 + "?" + string(1500, 'x'), 0}, A{"pem", at("pem"), 1}, A{"metadata", "http://169.254.169.254/latest", 0}, A{"trailing", at("trailing"), 1}, A{"errorpage", at("errorpage"), 1}})
        add({a.n, false, a.asks, UN, F::Issuer, {}, string("address: ") + a.n, true}, "i1", {a.u});
    add({"noaddress", false, 0, UN, F::Issuer, {}, "names no address", true}, "i1", {});
    { add({"damaged", false, 1, UN, F::Issuer, {}, "signature of the leaf damaged"}, "i1", {i1}); string d = der(E["leaf-damaged"]); d[d.size() - 3] ^= 1; const auto* p = reinterpret_cast<const unsigned char*>(d.data()); Ent e{shared_ptr<X509>(d2i_X509(nullptr, &p, (long)d.size()), X509_free), E["leaf-damaged"].k}; SSL_CTX_free(S.of["damaged"].c); S.add("damaged", e, {}); }
    // an authority with a new key under its old name, and leaves that do not say which key they mean
    { Opt o; o.cn = "same"; o.ids = false; o.aia = {at("root.der")}; ca("v1", "root", o); ca("v2", "root", o); Opt l; l.ids = false; add({"byold", true, 1, CO, F::None, {}, "signed with the first key"}, "v1", {at("same.der")}, {}, l); add({"bynew", true, 1, CO, F::None, {}, "signed with the second key"}, "v2", {at("same.der")}, {}, l); }
    I.files["same.der"] = der(E["v1"]); K.pop_back();                                            // bynew has a section of its own
    { Opt o; o.to = 3; o.aia = {at("root.der")}; }                                                // made when it is needed: brief
    S.add("again", E["leaf-missing"], {}, true);
    // one CA, one key, two certificates: one may only sign example.org
    { Opt o; o.cn = "two"; o.key = ec(); o.ids = false; ca("two-free", "root", o); o.ext = {{NID_name_constraints, "critical,permitted;DNS:conly.localhost"}}; ca("two-tied", "root", o); Opt l; l.ids = false; add({"conly", true, 1, CO, F::None, {}, "its CA is tied to this name"}, "two-tied", {at("two-tied.der")}, {}, l); add({"free", true, 1, CO, F::None, {}, "the same CA without a limit"}, "two-free", {at("two-free.der")}, {}, l); }
    // one CA as a root of its own that nobody trusts, and signed by a trusted one, both in one file
    { Opt o; o.cn = "both"; o.key = ec(); ca("both-self", "", o); ca("both-cross", "root", o); PKCS7* p = PKCS7_new(); PKCS7_set_type(p, NID_pkcs7_signed); PKCS7_content_new(p, NID_pkcs7_data); for (const char* n : {"both-self", "both-cross"}) PKCS7_add_certificate(p, E[n].x.get()); unsigned char* d = nullptr; const int n = i2d_PKCS7(p, &d); I.files["both.p7c"] = string(reinterpret_cast<char*>(d), (size_t)n); OPENSSL_free(d); PKCS7_free(p); add({"crosssigned", true, 1, CO, F::None, {}, "its CA twice in one file"}, "both-cross", {at("both.p7c")}); }
    { Opt l; l.san = "DNS:xn--bcher-kva.localhost"; add({"xn--bcher-kva", true, 1, CO, F::None, {}, "a name that is not ASCII"}, "i1", {i1}, {}, l); }
    add({"hang", false, 1, UN, F::Issuer, {}, "the DNS never answers"}, "i1", {"http://x.hang:" + to_string(I.port) + "/i1.der"}); K.pop_back();
    add({"twosilent", false, 2, UN, F::Issuer, {}, "two silent addresses"}, "i1", {at("silent"), at("silent") + "2"}); K.pop_back();
    I.start([&](int c) { I.serve(c); }); S.start([&](int c) { S.serve(c); });
    H.ctx = [&](void* p) { X509_STORE_add_cert(SSL_CTX_get_cert_store(static_cast<SSL_CTX*>(p)), E["root"].x.get()); ERR_clear_error(); };

    auto get = [&](const string& n, const string& path = "", const string& m = "GET", const int32_t* cancel = nullptr) { core::HttpRequest q; q.url = "https://" + n + P + path; q.timeout_ms = 8000; q.method = m; if (m == "POST") q.body = "x=1"; q.cancel = cancel; return core::http().fetch(q); };
    struct Direct { CURLcode rc; tlschain::Report r; string text; };
    auto direct = [&](const string& n, function<bool()> stop = nullptr) { Direct d; char e[CURL_ERROR_SIZE] = ""; CURL* h = curl_easy_init(); curl_easy_setopt(h, CURLOPT_URL, ("https://" + n + P).c_str()); curl_easy_setopt(h, CURLOPT_CONNECT_ONLY, 1L); curl_easy_setopt(h, CURLOPT_ERRORBUFFER, e); d.rc = tlschain::perform(h, stop, nullptr, &d.r); d.text = e; curl_easy_cleanup(h); return d; };
    auto section = [&](const char* s) { kept().reset(); H.url_failed_ms = 60000; H.cert_failed_ms = 600000; I.delay = 0; if (getenv("VERBOSE")) printf("== %s\n", s); };

    section("as in the player that is shipped: a local address is refused");
    { H.port = "80"; H.allow_local = false; auto r = get("missing"); ok(!r.ok && I.count() == 0, "the port"); kept().reset(); H.port = to_string(I.port); r = get("missing"); ok(!r.ok && I.count() == 0 && r.cert == F::Issuer, "a name that leads to 127.0.0.1, judged on the socket"); H.allow_local = true; }

    section("every case, nothing kept from before");
    for (auto& c : K) { kept().reset(); const int a = I.count(); const auto t = C::now(); const auto r = get(c.name); const int asks = I.count() - a; const long ms = since(t);
        char b[300]; snprintf(b, sizeof b, "%-15s %-7s %5ld ms, %d requests, kept %zu, \"%s\"  (%s)", c.name.c_str(), r.ok ? "opens" : "refused", ms, asks, kept().size(), core::certFaultText(r.cert), c.why.c_str());
        ok(r.ok == c.want && asks == c.asks && r.cert == c.fault && (!r.ok || r.body == "hello") && (c.want || kept().size() == 0) && ms < (c.name == "slow" || c.name == "silent" ? 6500 : 3500), b); }
    section("what is reported");
    for (auto& c : K) if (c.name != "slow" && c.name != "silent") { kept().reset(); const auto d = direct(c.name); const string l = d.r.line(); ok((d.rc == CURLE_OK) == c.want && d.r.chain == c.chain && d.r.host == c.name + ".localhost" && d.r.fetched == c.asks && (d.r.verify != 0) == (c.chain == RE) && l.empty() == (c.chain == AS), c.name + ": " + l); }
    { kept().reset(); auto u = direct("forged").r.line(), k = direct("sentunknown").r.line(), w = direct("missing").r.line(), z = direct("missing").r.line(); ok(u.find("its issuer was not found") != string::npos && u.find("Left out by the server or unknown to this system") != string::npos && u.find("incomplete") == string::npos, "no claim about what is not known: " + u); ok(k.find("self-signed certificate in certificate chain") != string::npos, k); ok(w.find("completed (1 request)") != string::npos && z.find("completed (0 requests)") != string::npos, w); for (auto& s : {u, k, w, z}) ok(s.find("http") == string::npos && s.find('/') == string::npos, "no address in the line"); }
    { said.clear(); tlschain::logTo() = say; get("missing"); get("missing"); get("complete"); get("expired"); get("expired"); get("forged"); tlschain::logTo() = nullptr; lock_guard<mutex> l(said_m); ok(said.size() == 3, "each line once, nothing about an ordinary connection: " + to_string(said.size())); for (auto& s : said) if (getenv("VERBOSE")) printf("     %s\n", s.c_str()); }

    section("every wrong case again, with all good issuers kept");
    for (const char* n : {"missing2", "gap"}) get(n); { const auto d = direct("deep"); ok(d.rc == CURLE_OK, "deep needs only two more now"); }
    for (auto& c : K) if (!c.want && c.name != "deep") { const auto t = C::now(); const auto r = get(c.name); ok(r.ok == c.known && since(t) < 3500, c.name + (r.ok ? " opens, its real issuer is good and known" : string(" refused, ") + core::certFaultText(r.cert))); }
    section("false certificates forced among the kept ones");
    { const vector<const char*> w = {"fake", "ui", "uroot", "noca", "code", "nc", "weak", "x-a", "x-b", "under", "plen", "crit", "iold"}; for (auto n : w) kept().add(E[n].x.get()); ok(kept().size() >= w.size() - 1, "they are in: " + to_string(kept().size()));
      for (auto& c : K) if (!c.want && !c.known) ok(!get(c.name).ok, c.name + " stays refused"); const auto u = direct("purpose"); ok(u.text.find("unsuitable certificate purpose") != string::npos && u.r.verify == X509_V_ERR_INVALID_PURPOSE, "libcurl gets the real reason as well: " + u.text);
      ok(get("missing2").ok && get("gap").ok, "good chains are completed all the same"); }

    section("kept: no request and no second handshake");
    { get("missing"); const int i = I.count(), h = S.count(S.hello, "missing"); ok(get("missing").ok && I.count() == i && S.count(S.hello, "missing") == h + 1, "one handshake, no request"); kept().reset(); ok(get("missing").ok && I.count() == i + 1, "after a restart it is asked for again"); }
    section("an authority replaced its certificate under the same name");
    { ok(get("byold").ok && kept().size() == 1, "the old one"); I.set("same.der", der(E["v2"])); const int i = I.count(); ok(get("bynew").ok && I.count() == i + 1 && kept().size() == 2, "the new one is fetched although the old one is kept"); ok(get("byold").ok && get("bynew").ok && I.count() == i + 1, "both are found again"); I.set("same.der", der(E["v1"])); }
    section("a kept certificate runs out");
    { Opt o; o.to = 3; o.aia = {at("root.der")}; const Ent b = make("brief", &E["root"], o); I.set("brief.der", der(b)); Opt l; l.ca = false; l.aia = {at("brief.der")}; l.san = "DNS:brief.localhost"; { lock_guard<mutex> g(S.d); S.add("brief", make("brief", &b, l), {}); } const auto t = C::now(); const bool one = get("brief").ok; const int i = I.count(); const bool two = get("brief").ok; if (since(t) < 2000) ok(one && two && I.count() == i, "used while it is valid"); this_thread::sleep_for(4s); ok(!get("brief").ok && I.count() == i + 1 && kept().all().empty(), "and not afterwards"); }
    section("limits of the memory");
    { const KeyP k = ec(); Opt o; o.key = k; for (int i = 0; i < 200; ++i) kept().add(make("n" + to_string(i), &E["root"], o).x.get()); ok(kept().size() == tlschain::kMaxKept, to_string(kept().size()) + " after 200"); ok(get("missing").ok && kept().size() == tlschain::kMaxKept, "a new one takes the place of the oldest"); for (int i = 0; i < 500; ++i) kept().fail("u" + to_string(i), 60000); ok(kept().failures() <= tlschain::kMaxFailed, "failures: " + to_string(kept().failures())); }
    section("an address that failed is left alone for a while");
    ok(tlschain::TestHooks().url_failed_ms == 60000 && tlschain::TestHooks().cert_failed_ms == 600000, "a minute for an address that is dead, ten for one that has the wrong thing");
    for (const char* n : {"http404", "garbage"}) for (bool url : {true, false}) { const bool mine = url == (string(n) == "http404"); H.url_failed_ms = url ? 3000 : 60000; H.cert_failed_ms = url ? 60000 : 3000; kept().reset(); get(n); const int i = I.count(); for (int k = 0; k < 3; ++k) get(n); ok(I.count() == i, string(n) + ": three more tries, no request"); this_thread::sleep_for(3100ms); get(n); ok(I.count() == i + mine, string(n) + (mine ? ": asked again later" : ": the other time does not count")); }
    section("a bad certificate cannot close the address of a good authority");
    { ok(!get("damaged").ok && !get("forged").ok && get("missing").ok, "i1.der is still asked for the next station"); kept().reset(); get("damaged"); const int i = I.count(); get("damaged"); ok(I.count() == i, "the bad one itself is not asked for again"); }
    section("nothing private in the request for an issuer");
    { I.whole.clear(); core::HttpRequest q; q.url = "https://missing" + P + "x?token=SECRETVALUE"; q.timeout_ms = 8000; q.headers = {{"Cookie", "c=SECRETVALUE"}, {"Authorization", "Bearer SECRETVALUE"}, {"Referer", "https://SECRETVALUE/"}}; ok(core::http().fetch(q).ok && I.whole.size() == 1 && I.whole[0] == "GET /i1.der HTTP/1.1\r\nHost: localhost:" + to_string(I.port) + "\r\nAccept: */*\r\n\r\n", "the whole request"); }
    section("redirects and POST");
    { auto r = get("complete", "to/missing"); ok(r.ok && r.body == "hello", "redirect to a server with a missing issuer"); kept().reset(); r = get("missing", "to/missing2"); ok(r.ok && r.body == "hello" && r.status == 200 && kept().size() == 2, "both missing, one after the other"); kept().reset(); r = get("complete", "to/expired"); ok(!r.ok && r.cert == F::Date && r.status == 0 && !r.read_error, "redirect to an expired one");
      kept().reset(); ok(get("missing", "", "POST").ok, "POST"); kept().reset(); const int n = S.count(S.asked, "POST complete/to/missing"); r = get("complete", "to/missing", "POST"); ok(S.count(S.asked, "POST complete/to/missing") == n + 1 && r.body != "hello", "a POST that reached a server is not sent twice"); }
    section("a report names the server that it is about");
    { auto via = [&](const string& n, const string& path, bool repeat = true) { Direct d; string sink; CURL* h = curl_easy_init(); curl_easy_setopt(h, CURLOPT_URL, ("https://" + n + P + path).c_str()); curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L); curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, +[](char*, size_t s, size_t k, void*) { return s * k; }); d.rc = tlschain::perform(h, nullptr, [&] { return repeat; }, &d.r); curl_easy_cleanup(h); return d; };
      get("missing"); auto a = via("missing", "to/complete"); ok(a.rc == CURLE_OK && a.r.chain == CO && a.r.host == "missing.localhost", "the first of two, not the last: " + a.r.line());
      kept().reset(); a = via("complete", "to/missing"); ok(a.rc == CURLE_OK && a.r.chain == CO && a.r.host == "missing.localhost" && a.r.fetched == 1, "the last of two: " + a.r.line());
      kept().reset(); const int i = I.count(); a = via("missing", "", false); ok(a.rc != CURLE_OK && I.count() == i && a.r.chain == UN && a.r.host == "missing.localhost" && a.r.line().find("not looked for") != string::npos, a.r.line()); }
    section("a file");
    { core::HttpRequest q; q.url = "https://missing" + P; q.timeout_ms = 8000; const string to = (filesystem::temp_directory_path() / "f.bin").string(); auto r = core::http().fetchToFile(q, to, {}); ok(r.ok && filesystem::file_size(to) == 5, "downloaded, with one copy of its content"); q.url = "https://expired" + P; r = core::http().fetchToFile(q, to, {}); ok(!r.ok && r.cert == F::Date && !filesystem::exists(to), "refused, nothing left behind"); }
    section("16 at once");
    { I.delay = 100; const int i = I.count(); atomic<int> g{0}; S.together(); vector<thread> T; for (int k = 0; k < 16; ++k) T.emplace_back([&, k] { g += get(k % 2 ? "missing2" : "missing").ok; }); for (auto& t : T) t.join(); ok(g == 16 && I.count() - i <= 3, to_string(g.load()) + " of 16 open, " + to_string(I.count() - i) + " requests for 2 issuers"); const size_t k = S.together(); ok(k >= 8, to_string(k) + " connections at one time"); }
    section("stop");
    { int32_t c = 0; thread t([&] { this_thread::sleep_for(300ms); atomic_ref<int32_t>(c).store(1); }); const auto t0 = C::now(); const auto r = get("silent", "", "GET", &c); t.join(); ok(!r.ok && r.cancelled && r.cert == F::None && since(t0) < 2000, "while an issuer is fetched, after " + to_string(since(t0)) + " ms"); ok(kept().failures() == 0, "and the address is not marked for it");
      const int i = I.count("slow"); thread a([&] { get("slow"); }); this_thread::sleep_for(300ms); c = 0; thread u([&] { this_thread::sleep_for(300ms); atomic_ref<int32_t>(c).store(1); }); const auto t1 = C::now(); const auto w = get("slow", "", "GET", &c); u.join(); ok(w.cancelled && since(t1) < 1200 && I.count("slow") == i + 1, "while another one fetches the same, after " + to_string(since(t1)) + " ms"); a.join(); ok(get("missing").ok, "and the next one works"); }
    section("a slow server stops nobody else");
    { thread a([&] { get("twosilent"); }); this_thread::sleep_for(300ms); auto t = C::now(); const bool m = get("missing2").ok; ok(m && since(t) < 1500, "another address: " + to_string(since(t)) + " ms"); kept().reset(); const int i = I.count("silent"); t = C::now(); const auto d = direct("silent"); ok(d.rc != CURLE_OK && I.count("silent") == i + 1 && since(t) >= 6500 && since(t) < 8500, "the same address: a wait of 2 s, then an own try, " + to_string(since(t)) + " ms, " + d.text + ", " + d.r.line()); a.join(); }
    section("a DNS that never answers");
    { int32_t c = 0; thread u([&] { this_thread::sleep_for(500ms); atomic_ref<int32_t>(c).store(1); }); auto t = C::now(); const auto r1 = get("hang", "", "GET", &c); ok(r1.cancelled && since(t) < 1500 && g_dns_asked == 1, "stop, after " + to_string(since(t)) + " ms"); u.join(); t = C::now(); const bool m = get("hang").ok; ok(!m && since(t) < 6500, "limit, after " + to_string(since(t)) + " ms"); { lock_guard<mutex> l(g_dns_m); g_dns_free = true; } g_dns.notify_all(); }
    section("no time left is no time, not no limit");
    for (long ms : {0L, -1L}) { string b; const int i = I.count(); const auto t = C::now(); const bool f = tlschain::fetch(at("silent"), ms, [&] { return since(t) > 3000; }, b); ok(!f && since(t) < 100 && I.count() == i, to_string(ms) + " ms: over after " + to_string(since(t)) + " ms"); }
    section("one CA with two certificates");
    { ok(get("free").ok && get("conly").ok, "both"); kept().reset(); ok(get("conly").ok, "the tied one is kept"); const int i = I.count(); const auto d = direct("free"); ok(d.rc == CURLE_OK && I.count() == i + 1 && d.r.chain == CO, "the other station opens all the same: " + d.r.line()); ok(get("free").ok && get("conly").ok && I.count() == i + 1 && kept().size() == 1, "and then without a request"); }
    section("a name written in another way");
    { for (const string& u : {"https://b\xc3\xbc" "cher" + P, "https://missing.localhost.:" + to_string(S.port) + "/"}) { kept().reset(); core::HttpRequest q; q.url = u; q.timeout_ms = 8000; const auto a = core::http().fetch(q); ok(a.ok && a.body == "hello", u + " " + core::certFaultText(a.cert)); } }
    section("handshakes of other threads leave the request alone");
    { auto p = make_shared<tlschain::Peer>(); SSL_CTX* c = SSL_CTX_new(TLS_client_method()); SSL_CTX_set_verify(c, SSL_VERIFY_PEER, nullptr); X509_STORE_add_cert(SSL_CTX_get_cert_store(c), E["root"].x.get()); SSL_CTX_set_cert_verify_callback(c, &tlschain::Peer::verify, p.get()); p->begin(); atomic<int> n{0};
      auto shake = [&] { const int f = ::socket(AF_INET, SOCK_STREAM, 0); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons((uint16_t)S.port); if (::connect(f, (sockaddr*)&a, sizeof a) == 0) { SSL* s = SSL_new(c); SSL_set_fd(s, f); SSL_set_tlsext_host_name(s, "missing.localhost"); n += SSL_connect(s) != 1; SSL_free(s); } ::close(f); };
      S.together(); vector<thread> T; for (int k = 0; k < 4; ++k) T.emplace_back([&] { for (int i = 0; i < 25; ++i) shake(); }); for (auto& x : T) x.join(); ok(n == 100 && !p->pending() && p->report.host.empty(), to_string(n.load()) + " refused, nothing left behind"); { const size_t k = S.together(); ok(k >= 2, to_string(k) + " connections at one time"); } shake(); ok(p->pending() && p->report.host == "missing.localhost", "its own thread does"); p->end(); p->clear(); shake(); ok(!p->pending(), "and not after the request"); SSL_CTX_free(c); ERR_clear_error(); }

    section("everything together may take 8 s");
    { I.delay = 3000; const auto t = C::now(); const auto d = direct("deep"); ok(d.rc != CURLE_OK && d.r.fetched == 3 && since(t) >= 7500 && since(t) < 9500, to_string(since(t)) + " ms, " + to_string(d.r.fetched) + " requests"); kept().reset();
      core::HttpRequest q; q.url = "https://missing" + P + "to/missing2/to/deep"; q.timeout_ms = 60000; const auto t1 = C::now(); const auto r = core::http().fetch(q); ok(!r.ok && kept().size() == 2 && since(t1) >= 7500 && since(t1) < 10000, "three servers on the way share them: " + to_string(since(t1)) + " ms, kept " + to_string(kept().size())); }
    section("where a proxy is set nobody is asked directly");
    { for (const char* n : {"http_proxy", "https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY"}) { setenv(n, "http://127.0.0.1:1", 1); setenv("no_proxy", "*", 1); const int i = I.count(); const auto d = direct("missing"); ok(d.rc != CURLE_OK && I.count() == i && d.r.chain == UN && d.r.line().find("proxy") != string::npos, string(n) + ": " + d.r.line()); unsetenv(n); unsetenv("no_proxy"); } ok(get("missing").ok, "without one it works"); setenv("ALL_PROXY", "http://127.0.0.1:1", 1); setenv("no_proxy", "*", 1); ok(get("missing").ok, "what is kept is used all the same"); unsetenv("ALL_PROXY"); unsetenv("no_proxy"); }
    section("a second handshake long after the request");
    { CURL* h = curl_easy_init(); curl_easy_setopt(h, CURLOPT_URL, ("https://missing.localhost:" + to_string(S.port) + "/").c_str()); curl_easy_setopt(h, CURLOPT_CONNECT_ONLY, 1L); SSL_CTX_set_max_proto_version(S.of["complete"].c, TLS1_2_VERSION); const CURLcode a = tlschain::perform(h, nullptr); size_t n = 0; const int before = S.count(S.hello, "missing"); curl_easy_send(h, "again\n", 6, &n); string in; char b[64]; int after = 0;
      for (int i = 0; i < 200 && in.empty(); ++i) { size_t g = 0; const CURLcode x = curl_easy_recv(h, b, sizeof b, &g); if (x == CURLE_OK && g) in.append(b, g); else if (x != CURLE_AGAIN) break; if (S.count(S.hello, "missing") > before && ++after == 20) curl_easy_send(h, "y", 1, &n); this_thread::sleep_for(20ms); }
      const int hellos = S.count(S.hello, "missing") - before; curl_easy_cleanup(h); SSL_CTX_set_max_proto_version(S.of["complete"].c, 0); ok(a == CURLE_OK && in == "x" && hellos == 1 && S.count(S.asked, "again done") == 1, "a real one: connected " + to_string(a) + ", received \"" + in + "\""); }
    section("the trusted roots of the connection are not changed");
    { const auto keep = H.ctx; size_t n = 0, first = 0; bool leaked = false; H.ctx = [&](void* p) { keep(p); STACK_OF(X509)* a = X509_STORE_get1_all_certs(SSL_CTX_get_cert_store(static_cast<SSL_CTX*>(p))); n = (size_t)sk_X509_num(a); if (!first) first = n; for (int i = 0; i < sk_X509_num(a); ++i) for (auto& k : kept().all()) leaked |= !X509_cmp(k.get(), sk_X509_value(a, i)); sk_X509_pop_free(a, X509_free); }; get("missing2"); get("missing2"); H.ctx = keep; ok(!leaked && n == first && kept().size() == 2, to_string(n) + " trusted before and after, 2 kept, none of them trusted"); }
    section("the slot in OpenSSL is given back");
    { auto p = make_shared<tlschain::Peer>(); SSL_CTX* c = SSL_CTX_new(TLS_client_method()); auto* s = new tlschain::Slot; auto* mine = new tlschain::PeerPtr(p); SSL_CTX_set_ex_data(c, s->i, mine); delete s; SSL_CTX_free(c); ok(p.use_count() == 2, "nothing of an unloaded plugin is called"); delete mine; tlschain::Slot t; c = SSL_CTX_new(TLS_client_method()); SSL_CTX_set_ex_data(c, t.i, new tlschain::PeerPtr(p)); SSL_CTX_free(c); ok(p.use_count() == 1, "while it is there, all is freed"); }
    section("damaged files");
    { mt19937 g(7); size_t got = 0; vector<string> B = {I.files["i1.der"], I.files["i2.der"], I.files["bundle.p7c"], I.files["nc.der"], I.files["weak.der"]}; for (int i = 0; i < 20000; ++i) { string s = B[g() % B.size()]; for (unsigned k = 1 + g() % 6; k--;) switch (g() % 4) { case 0: s[g() % s.size()] = (char)g(); break; case 1: s.resize(1 + g() % s.size()); break; case 2: s.insert(g() % s.size(), 1 + g() % 40, (char)g()); break; default: if (s.size() > 4) s[g() % 4 + (s.size() > 60 ? g() % 50 : 0)] ^= (char)0x80; } const auto r = tlschain::parse(s); got += !r.empty(); for (auto& c : r) { (void)tlschain::signedBy(E["leaf-missing"].x.get(), c.get()); (void)tlschain::inDate(c.get()); } } ok(true, "20000 read, " + to_string(got) + " still gave a certificate"); }
    section("only with the OpenSSL that libcurl uses");
    { const string v = string("OpenSSL/") + OpenSSL_version(OPENSSL_VERSION_STRING); int w = tlschain::sameOpenSsl(v.c_str()) ? 0 : 1; for (const char* o : {"GnuTLS/3.8.9", "OpenSSL/1.1.1w", "OpenSSL/3.0.0-x", "OpenSSL/9.1.1", "BoringSSL", "LibreSSL/4.0.0", "wolfSSL/5.7.2", "Schannel", "(OpenSSL/3.5.6) GnuTLS/3.8.9", ""}) w += tlschain::sameOpenSsl(o); w += tlschain::sameOpenSsl(nullptr); ok(w == 0, "12 names"); }
    section("the text of an address");
    { H.port = "80"; for (const char* u : {"http://yr1.i.lencr.org/", "http://crt.example.com/a.crt", "http://crt.example.com:80/a.crt", "HTTP://EXAMPLE.com/a", "http://[2606:4700::1]/a"}) ok(tlschain::allowedUrl(u), string("allowed ") + u);
      for (const string& u : {string(""), string("http://a.com:8080/x"), string("http://a.com:443/x"), string("https://a.com/x"), string("https://a.com:80/x"), string("ftp://a.com:80/x"), string("ftp://a.com/x"), string("file:///etc/passwd"), string("ldap://a.com/x"), string("gopher://a.com/x"), string("dict://a.com/x"), string("//a.com/x"), string("a.com/x"), string("http://user@a.com/x"), string("http://user:pass@a.com/x"), string("http://"), "http://a.com/" + string(1100, 'x')}) ok(!tlschain::allowedUrl(u), "refused " + u.substr(0, 60)); H.port = to_string(I.port); }
    section("the number of an address");
    { auto t4 = [](const char* a) { sockaddr_in s{}; s.sin_family = AF_INET; inet_pton(AF_INET, a, &s.sin_addr); return tlschain::isPublic((sockaddr*)&s); }; auto t6 = [](const char* a) { sockaddr_in6 s{}; s.sin6_family = AF_INET6; inet_pton(AF_INET6, a, &s.sin6_addr); return tlschain::isPublic((sockaddr*)&s); };
      for (const char* a : {"0.0.0.0","10.1.2.3","100.64.0.1","100.127.255.255","127.0.0.1","127.9.9.9","169.254.169.254","172.16.0.1","172.31.255.255","192.0.0.1","192.0.2.5","192.88.99.1","192.168.1.1","198.18.0.1","198.19.255.255","198.51.100.1","203.0.113.1","224.0.0.1","239.1.1.1","240.0.0.1","255.255.255.255"}) ok(!t4(a), string("refused ") + a);
      for (const char* a : {"1.1.1.1","9.255.255.255","11.0.0.0","100.63.255.255","100.128.0.0","126.1.1.1","128.0.0.1","172.15.0.1","172.32.0.1","192.167.1.1","192.169.0.1","223.255.255.255"}) ok(t4(a), string("allowed ") + a);
      for (const char* a : {"::","::1","fe80::1","fc00::1","fd12::1","ff02::1","::ffff:127.0.0.1","::ffff:8.8.8.8","::127.0.0.1","2001:db8::1","2001::1","2002:7f00:1::","3fff::1","64:ff9b::7f00:1","64:ff9b::a9fe:a9fe","64:ff9b:1::1","100::1"}) ok(!t6(a), string("refused ") + a);
      for (const char* a : {"2606:4700::1","2a02:26f0::1","2001:4860::8888","64:ff9b::808:808"}) ok(t6(a), string("allowed ") + a); }

    section("stations");
    { auto play = [&](const string& n, const string& path) { StreamSource s(core::http()); const bool o = s.open("https://" + n + P + path); float x[512]; double sum = 0; const auto t = C::now(); while (since(t) < 6000 && sum == 0 && s.lastError().empty()) { s.readFrames(x, s.isPrebuffered() ? 256 : 0); if (s.isPrebuffered()) for (float f : x) sum += fabs((double)f); this_thread::sleep_for(2ms); } const string e = s.lastError(); s.close(); return make_pair(o && sum > 0, e); };
      for (const char* path : {"live", "i.m3u8"}) { kept().reset(); const auto a = play("missing", path), b = play("complete", path), c = play("expired", path), d = play("unknownroot", path), e = play("noaddress", path); (void)e; ok(a.first && b.first, string(path) + ": both are heard"); ok(!c.first && !d.first, string(path) + ": the bad ones are not"); ok(!S.count(S.asked, string("GET expired/") + path) && !S.count(S.asked, string("GET unknownroot/") + path), "and never got a request"); }
      kept().reset(); I.delay = 5000; StreamSource s(core::http()); thread o([&] { s.open("https://missing" + P + "live"); }); this_thread::sleep_for(700ms); const auto t = C::now(); s.close(); o.join(); ok(since(t) < 2500, "leaving a station while its issuer is fetched: " + to_string(since(t)) + " ms"); }

    section(""); S.stop(); I.stop(); printf("%s, %d checks, %d wrong\n", bad ? "FAILED" : "PASSED", good + bad, bad); 
    kept().add(E["i1"].x.get()); thread([] { for (;;) (void)kept().all(); }).detach(); return bad != 0;             // see Linger
}
