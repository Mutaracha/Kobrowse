#ifndef KOBROWSE_IO_TEST_COUNTERS_H
#define KOBROWSE_IO_TEST_COUNTERS_H

// Counts application I/O entry points in the host UI test, not syscalls or blocks.
#ifdef KOBROWSE_SETTINGS_TEST
namespace KobrowseIoTest {
struct Counts {
    unsigned qtListings = 0, rawFallbacks = 0, rootDiagnostics = 0;
    unsigned configReads = 0, configWrites = 0, logAppends = 0;
};
inline Counts &counts() { static Counts value; return value; }
}
#define KOBROWSE_COUNT_IO(field) (++KobrowseIoTest::counts().field)
#else
#define KOBROWSE_COUNT_IO(field) ((void)0)
#endif
#endif
