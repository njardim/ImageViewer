// Folder navigation: the list of viewable files next to the current image.
#pragma once

#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>

enum class FolderSort { Name, Modified, Size };
// Which of a folder's supported images are listed (the owner, D-130): all of them; a group of
// formats, each with every extension of its formats (JPEG: .jpg, .jpeg, .jpe, .jfif, .jfi, .jif); or
// the extensions the user writes.
enum class FolderFilter { All, Raw, NonRaw, Jpeg, Png, Gif, Svg, Extensions };

// Names compare as the system's file systems do: without case on Windows and macOS.
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
inline constexpr Qt::CaseSensitivity kFileNameCase = Qt::CaseInsensitive;
#else
inline constexpr Qt::CaseSensitivity kFileNameCase = Qt::CaseSensitive;
#endif

// A file's size and modification time, as read when it was listed.
struct FileStamp {
    qint64 size = -1;
    QDateTime modified;
};

// A folder's supported images, sorted, and each one's stamp: what the gallery compares its
// thumbnails with, so that the interface's thread never asks the disk (a network share answers
// in milliseconds).
struct FolderListing {
    QStringList files;
    QHash<QString, FileStamp> stamps; // by path
    int filteredOut = 0; // supported images the filter left out
};

// A file name as it may be shown: no control or bidirectional-override characters, which
// could disguise it (".png" shown for a name ending in ".exe"). File operations keep the real name.
QString displayFileName(const QString &name);

// The extensions a user writes for FolderFilter::Extensions, ".jpg, .png" or "jpg png" alike (commas,
// semicolons or spaces between them): those this build opens, in lower case and without the dot, each
// once, in the order written. What it does not open is left out.
QStringList parseExtensions(const QString &text);
// The same list as the Settings show it: ".jpg, .png".
QString extensionsText(const QStringList &extensions);
// The suffixes (lower case, no dot) that `filter` lists, `extensions` for FolderFilter::Extensions;
// empty when it lists every supported image (FolderFilter::All, or no extension written).
QSet<QString> filterSuffixes(FolderFilter filter, const QStringList &extensions);

// The supported image files in `directory`, as absolute paths. Names sort in natural order
// (case-insensitive, "img2" before "img10"); dates and sizes fall back to it on ties. With `only`
// (filterSuffixes()), just the files with those suffixes, and the file named `keep` (the image
// shown, which the user opened) in its place whatever its suffix.
FolderListing listImages(const QString &directory, FolderSort sort = FolderSort::Name, bool descending = false,
                         const QSet<QString> &only = {}, const QString &keep = {});
