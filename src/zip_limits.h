#ifndef KOBROWSE_ZIP_LIMITS_H
#define KOBROWSE_ZIP_LIMITS_H
#include <QtGlobal>
namespace ZipLimits {
const quint64 maxDirectory = 4 * 1024 * 1024;
const quint64 maxFile = 256 * 1024 * 1024;
const quint64 maxTotal = 1024ULL * 1024 * 1024;
const int maxEntries = 10000;
}
#endif
