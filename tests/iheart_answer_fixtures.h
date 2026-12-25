// Synthetic answers for trackHistory and currentTrackMeta. No recorded data.
// $N = now, $S = now-60 (start), $E = now+180 (end), $P = now-600, $Q = now-420.
#pragma once
#include <ctime>
#include <string>
#include <vector>
struct Fx { const char* name; const char* body; };
#define GOOD R"({"artist":"Good Artist","title":"Good Title","startTime":$P,"endTime":$E,"trackDuration":780})"
#define REST R"(,"endTime":$E,"trackDuration":240,"artist":"New Artist","title":"New Title"})"
static const std::vector<Fx> kHistory = {
  {"valid",               R"({"data":[{"startTime":$S)" REST "]}"},
  // startTime
  {"start-null",          R"({"data":[{"startTime":null)" REST "]}"},
  {"start-missing",       R"({"data":[{"x":1)" REST "]}"},
  {"start-empty-string",  R"({"data":[{"startTime":"")" REST "]}"},
  {"start-number-string", R"({"data":[{"startTime":"$S")" REST "]}"},
  {"start-iso-string",    R"({"data":[{"startTime":"2026-12-23T10:00:00Z")" REST "]}"},
  {"start-true",          R"({"data":[{"startTime":true)" REST "]}"},
  {"start-object",        R"({"data":[{"startTime":{})" REST "]}"},
  {"start-array",         R"({"data":[{"startTime":[])" REST "]}"},
  {"start-float",         R"({"data":[{"startTime":$S.5)" REST "]}"},
  {"start-milliseconds",  R"({"data":[{"startTime":$S000)" REST "]}"},
  {"start-negative",      R"({"data":[{"startTime":-5)" REST "]}"},
  {"start-1e300",         R"({"data":[{"startTime":1e300)" REST "]}"},
  // other fields of a usable entry
  {"end-null",            R"({"data":[{"startTime":$S,"endTime":null,"trackDuration":240,"artist":"New Artist","title":"New Title"}]})"},
  {"end-string",          R"({"data":[{"startTime":$S,"endTime":"soon","trackDuration":240,"artist":"New Artist","title":"New Title"}]})"},
  {"duration-null",       R"({"data":[{"startTime":$S,"endTime":$E,"trackDuration":null,"artist":"New Artist","title":"New Title"}]})"},
  {"end-duration-missing",R"({"data":[{"startTime":$P,"artist":"New Artist","title":"New Title"}]})"},
  {"artist-null",         R"({"data":[{"startTime":$S,"endTime":$E,"artist":null,"title":"New Title"}]})"},
  {"title-null",          R"({"data":[{"startTime":$S,"endTime":$E,"artist":"New Artist","title":null}]})"},
  {"title-number",        R"({"data":[{"startTime":$S,"endTime":$E,"artist":"New Artist","title":1999}]})"},
  // mixed: a good entry beside a bad one
  {"mixed-null-first",    R"({"data":[{"startTime":null)" REST "," GOOD "]}"},
  {"mixed-null-last",     R"({"data":[)" GOOD R"(,{"startTime":null)" REST "]}"},
  {"mixed-string-last",   R"({"data":[)" GOOD R"(,{"startTime":"")" REST "]}"},
  {"mixed-entry-null",    R"({"data":[null,)" GOOD "]}"},
  {"mixed-entry-number",  R"({"data":[)" GOOD ",7]}"},
  {"mixed-missing-first", R"({"data":[{"x":1)" REST "," GOOD "]}"},
  // shape of the answer
  {"data-empty",          R"({"data":[]})"},
  {"data-null",           R"({"data":null})"},
  {"data-object",         R"({"data":{}})"},
  {"data-missing",        R"({})"},
  {"root-null",           "null"},
  {"root-array",          "[]"},
  {"not-json",            "<html>busy</html>"},
  {"cut-off",             R"({"data":[{"startTime":1)"},
  {"empty-body",          ""},
};
#define CT R"("endTime":$E000,"artist":"New Artist","title":"New Title")"
static const std::vector<Fx> kCurrent = {
  {"valid",               R"({"startTime":$S000,"trackDuration":240,"trackId":7,"imagePath":"http://i/x.jpg",)" CT "}"},
  {"start-null",          R"({"startTime":null,)" CT "}"},
  {"start-missing",       "{" CT "}"},
  {"start-empty-string",  R"({"startTime":"",)" CT "}"},
  {"start-iso-string",    R"({"startTime":"2026-12-23T10:00:00Z",)" CT "}"},
  {"end-null",            R"({"startTime":$S000,"endTime":null,"trackDuration":240,"artist":"New Artist","title":"New Title"})"},
  {"end-duration-missing",R"({"startTime":$P000,"artist":"New Artist","title":"New Title"})"},
  {"duration-null",       R"({"startTime":$S000,"trackDuration":null,)" CT "}"},
  {"trackid-null",        R"({"startTime":$S000,"trackId":null,)" CT "}"},
  {"trackid-string",      R"({"startTime":$S000,"trackId":"7",)" CT "}"},
  {"artist-null",         R"({"startTime":$S000,"endTime":$E000,"artist":null,"title":"New Title"})"},
  {"title-null",          R"({"startTime":$S000,"endTime":$E000,"artist":"New Artist","title":null})"},
  {"album-null",          R"({"startTime":$S000,"album":null,)" CT "}"},
  {"image-null",          R"({"startTime":$S000,"imagePath":null,)" CT "}"},
  {"all-null",            R"({"startTime":null,"endTime":null,"artist":null,"title":null})"},
  {"root-empty-object",   "{}"},
  {"root-null",           "null"},
  {"root-array",          "[]"},
  {"root-string",         "\"x\""},
  {"not-json",            "<html>busy</html>"},
  {"cut-off",             R"({"startTime":1)"},
  {"empty-body",          ""},
};
inline std::string fill(std::string b) {
    const long long n = (long long)std::time(nullptr);
    const std::pair<const char*, long long> v[] = {{"$N",n},{"$S",n-60},{"$E",n+180},{"$P",n-600},{"$Q",n-420}};
    for (auto& [k, x] : v) for (size_t p; (p = b.find(k)) != std::string::npos;) b.replace(p, 2, std::to_string(x));
    return b;
}
inline std::string body(const std::vector<Fx>& t, const std::string& name) {
    for (auto& f : t) if (name == f.name) return fill(f.body);
    return fill(t[0].body);
}
