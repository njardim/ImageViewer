#include "folder.h"

#include "formats.h"

#include <QCollator>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <utility>
#include <vector>

QString displayFileName(const QString &name)
{
    QString shown = name;
    shown.removeIf([](QChar c) { return c.category() == QChar::Other_Control || c.category() == QChar::Other_Format; });
    return shown;
}

QStringList parseExtensions(const QString &text)
{
    static const QRegularExpression separators(QStringLiteral("[,;\\s]+"));
    const QStringList words = text.split(separators, Qt::SkipEmptyParts);
    if (words.isEmpty()) // the usual case: Settings::load() asks before anything else needs the registry
        return {};
    static const QSet<QString> supported(supportedSuffixes().begin(), supportedSuffixes().end());
    QStringList extensions;
    for (QString word : words) {
        word = word.toLower();
        while (word.startsWith(u'*') || word.startsWith(u'.')) // "*.jpg" and ".jpg" as "jpg"
            word.remove(0, 1);
        if (supported.contains(word) && !extensions.contains(word))
            extensions.append(word);
    }
    return extensions;
}

QString extensionsText(const QStringList &extensions)
{
    QStringList dotted;
    dotted.reserve(extensions.size());
    for (const QString &extension : extensions)
        dotted.append(u'.' + extension);
    return dotted.join(QStringLiteral(", "));
}

QSet<QString> filterSuffixes(FolderFilter filter, const QStringList &extensions)
{
    // A group is every extension of its formats in the registry (D-38): PNG takes Animated PNG's too.
    const auto of = [](std::initializer_list<const char *> ids) {
        QSet<QString> set;
        for (const Format &format : formats())
            for (const char *id : ids)
                if (qstrcmp(format.id, id) == 0)
                    for (const QString &suffix : format.suffixes())
                        set.insert(suffix);
        return set;
    };
    switch (filter) {
    case FolderFilter::All:
        return {};
    case FolderFilter::Raw:
        return of({"raw"});
    case FolderFilter::NonRaw: {
        QSet<QString> set(supportedSuffixes().begin(), supportedSuffixes().end());
        set.subtract(of({"raw"})); // no other format shares a camera RAW extension
        return set;
    }
    case FolderFilter::Jpeg:
        return of({"jpeg"});
    case FolderFilter::Png:
        return of({"png", "apng"});
    case FolderFilter::Gif:
        return of({"gif"});
    case FolderFilter::Svg:
        return of({"svg"});
    case FolderFilter::Extensions:
        return QSet<QString>(extensions.begin(), extensions.end());
    }
    return {};
}

FolderListing listImages(const QString &directory, FolderSort sort, bool descending, const QSet<QString> &only,
                         const QString &keep)
{
    static const QSet<QString> suffixes(supportedSuffixes().begin(), supportedSuffixes().end());

    const QFileInfoList entries = QDir(directory).entryInfoList(QDir::Files | QDir::Readable, QDir::NoSort);
    // Natural order ("img2" before "img10"), keyed once per file instead of per comparison.
    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    struct Item {
        qint64 key; // modification time (ms) or size; 0 when sorting by name
        QCollatorSortKey name;
        QString path;
        FileStamp stamp;
    };
    std::vector<Item> items;
    items.reserve(std::size_t(entries.size()));
    const QString keepName = QFileInfo(keep).fileName();
    int filteredOut = 0;
    for (const QFileInfo &info : entries) {
        if (info.fileName().startsWith(QLatin1String("._"))) // macOS resource-fork companions
            continue;
        const QString suffix = info.suffix().toLower();
        if (!suffixes.contains(suffix))
            continue;
        if (!only.isEmpty() && !only.contains(suffix)
            && (keepName.isEmpty() || info.fileName().compare(keepName, kFileNameCase) != 0)) {
            ++filteredOut;
            continue;
        }
        const FileStamp stamp{info.size(), info.lastModified()};
        const qint64 key = sort == FolderSort::Modified ? stamp.modified.toMSecsSinceEpoch()
                           : sort == FolderSort::Size   ? stamp.size
                                                        : 0;
        items.push_back({key, collator.sortKey(info.fileName()), info.absoluteFilePath(), stamp});
    }
    // Descending reverses the primary key only; equal keys keep the natural name order, so
    // the order is total and stable across re-listings.
    const bool reverseNames = descending && sort == FolderSort::Name;
    std::sort(items.begin(), items.end(), [descending, reverseNames](const Item &a, const Item &b) {
        if (a.key != b.key)
            return descending ? a.key > b.key : a.key < b.key;
        const int byName = a.name.compare(b.name);
        if (byName != 0)
            return reverseNames ? byName > 0 : byName < 0;
        return a.path < b.path; // names equal ignoring case: still a fixed order
    });
    FolderListing listing;
    listing.filteredOut = filteredOut;
    listing.files.reserve(qsizetype(items.size()));
    listing.stamps.reserve(qsizetype(items.size()));
    for (Item &item : items) {
        listing.stamps.insert(item.path, item.stamp);
        listing.files.append(std::move(item.path));
    }
    return listing;
}
