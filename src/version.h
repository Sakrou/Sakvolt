// One place for the version: shown in the diagnostics (main.cpp) and in the file details
// (res/app.rc). Keep it in step with the release tag.
#define SAKVOLT_VERSION     "0.4.0"
#define SAKVOLT_VERSION_NUM 0,4,0,0
#define SAKVOLT_WIDE_(s)    L##s
#define SAKVOLT_WIDE__(s)   SAKVOLT_WIDE_(s)
#define SAKVOLT_WIDE        SAKVOLT_WIDE__(SAKVOLT_VERSION)
