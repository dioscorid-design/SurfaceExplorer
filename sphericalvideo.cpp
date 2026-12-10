#include "sphericalvideo.h"

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QtEndian>

#include <cstring>
#include <optional>
#include <vector>

namespace {

// L'identificativo del box dei metadati sferici, versione 1 (Spherical Video
// RFC di Google): ffcc8263-f855-4a93-8814-587a02521fdd.
const unsigned char kSphericalUuid[16] = { 0xff, 0xcc, 0x82, 0x63, 0xf8, 0x55, 0x4a, 0x93,
                                           0x88, 0x14, 0x58, 0x7a, 0x02, 0x52, 0x1f, 0xdd };

// Un box: inizio, misura dell'intestazione (8, o 16 con la misura a 64 bit),
// misura intera, tipo.
struct Box {
    qint64 start = 0;
    qint64 header = 0;
    qint64 size = 0;
    QByteArray type;
    qint64 end() const { return start + size; }
    qint64 bodyStart() const { return start + header; }
};

// I box figli fra from e to (esclusa). Vuoto se una misura esce dai limiti.
std::optional<std::vector<Box>> children(const QByteArray &d, qint64 from, qint64 to)
{
    std::vector<Box> out;
    qint64 p = from;
    while (p < to) {
        if (to - p < 8) return std::nullopt;
        Box b;
        b.start = p;
        b.header = 8;
        b.size = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(d.constData() + p));
        b.type = d.mid(p + 4, 4);
        if (b.size == 1) {
            if (to - p < 16) return std::nullopt;
            b.header = 16;
            b.size = qint64(qFromBigEndian<quint64>(reinterpret_cast<const uchar *>(d.constData() + p + 8)));
        } else if (b.size == 0) {
            b.size = to - p;   // fino in fondo
        }
        if (b.size < b.header || b.size > to - p) return std::nullopt;
        out.push_back(b);
        p += b.size;
    }
    return out;
}

const Box *find(const std::vector<Box> &boxes, const char *type)
{
    for (const Box &b : boxes)
        if (b.type == type) return &b;
    return nullptr;
}

// La catena di box sotto parent (es. mdia, minf, stbl): l'ultimo, o niente.
std::optional<Box> path(const QByteArray &d, const Box &parent, std::initializer_list<const char *> types)
{
    Box cur = parent;
    for (const char *t : types) {
        const auto kids = children(d, cur.bodyStart(), cur.end());
        if (!kids) return std::nullopt;
        const Box *b = find(*kids, t);
        if (!b) return std::nullopt;
        cur = *b;
    }
    return cur;
}

bool isVideoTrack(const QByteArray &d, const Box &trak)
{
    // hdlr: versione e flag (4), pre_defined (4), handler_type (4).
    const auto hdlr = path(d, trak, { "mdia", "hdlr" });
    return hdlr && hdlr->size >= hdlr->header + 12 && d.mid(hdlr->bodyStart() + 8, 4) == "vide";
}

bool hasSphericalBox(const QByteArray &d, const Box &trak)
{
    const auto kids = children(d, trak.bodyStart(), trak.end());
    if (!kids) return false;
    for (const Box &b : *kids)
        if (b.type == "uuid" && b.size >= b.header + 16
            && memcmp(d.constData() + b.bodyStart(), kSphericalUuid, 16) == 0)
            return true;
    return false;
}

// Le misure dei box che contengono quello allungato crescono di delta (32 o 64 bit).
void growSize(QByteArray &d, const Box &b, qint64 delta)
{
    uchar *p = reinterpret_cast<uchar *>(d.data() + b.start);
    if (b.header == 16) qToBigEndian<quint64>(quint64(b.size + delta), p + 8);
    else qToBigEndian<quint32>(quint32(b.size + delta), p);
}

// Gli indirizzi dei blocchi (stco a 32 bit, co64 a 64) di ogni trak, piu' delta.
bool shiftChunkOffsets(QByteArray &d, const Box &moov, qint64 delta)
{
    const auto traks = children(d, moov.bodyStart(), moov.end());
    if (!traks) return false;
    for (const Box &trak : *traks) {
        if (trak.type != "trak") continue;
        const auto stbl = path(d, trak, { "mdia", "minf", "stbl" });
        if (!stbl) continue;
        const auto kids = children(d, stbl->bodyStart(), stbl->end());
        if (!kids) return false;
        for (const Box &t : *kids) {
            const bool wide = t.type == "co64";
            if (t.type != "stco" && !wide) continue;
            // versione e flag (4), numero di voci (4), voci.
            if (t.size < t.header + 8) return false;
            const quint32 n = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(d.constData() + t.bodyStart() + 4));
            const qint64 entry = wide ? 8 : 4;
            if (t.header + 8 + qint64(n) * entry > t.size) return false;
            uchar *p = reinterpret_cast<uchar *>(d.data() + t.bodyStart() + 8);
            for (quint32 i = 0; i < n; ++i, p += entry) {
                if (wide) {
                    qToBigEndian<quint64>(qFromBigEndian<quint64>(p) + quint64(delta), p);
                } else {
                    const quint64 v = quint64(qFromBigEndian<quint32>(p)) + quint64(delta);
                    if (v > 0xffffffffull) return false;   // non entra piu' in stco
                    qToBigEndian<quint32>(quint32(v), p);
                }
            }
        }
    }
    return true;
}

} // namespace

namespace SphericalVideo {

QByteArray metadataBox()
{
    const QByteArray xml =
        "<?xml version=\"1.0\"?>"
        "<rdf:SphericalVideo xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\" "
        "xmlns:GSpherical=\"http://ns.google.com/videos/1.0/spherical/\">"
        "<GSpherical:Spherical>true</GSpherical:Spherical>"
        "<GSpherical:Stitched>true</GSpherical:Stitched>"
        "<GSpherical:StitchingSoftware>Surface Explorer</GSpherical:StitchingSoftware>"
        "<GSpherical:ProjectionType>equirectangular</GSpherical:ProjectionType>"
        "</rdf:SphericalVideo>";
    QByteArray box(8, '\0');
    box.append(reinterpret_cast<const char *>(kSphericalUuid), 16);
    box.append(xml);
    qToBigEndian<quint32>(quint32(box.size()), reinterpret_cast<uchar *>(box.data()));
    memcpy(box.data() + 4, "uuid", 4);
    return box;
}

bool hasMetadata(const QByteArray &mp4)
{
    const auto top = children(mp4, 0, mp4.size());
    if (!top) return false;
    const Box *moov = find(*top, "moov");
    if (!moov) return false;
    const auto traks = children(mp4, moov->bodyStart(), moov->end());
    if (!traks) return false;
    for (const Box &trak : *traks)
        if (trak.type == "trak" && isVideoTrack(mp4, trak) && hasSphericalBox(mp4, trak)) return true;
    return false;
}

// Il moov (da solo, dall'inizio di moov) col box nel trak del video;
// shiftOffsets: i dati stanno dopo il moov, e i loro indirizzi scorrono.
// Uguale se c'era gia'; vuoto (con error) se non si riconosce.
static QByteArray injectedMoov(const QByteArray &moovBytes, bool shiftOffsets, QString *error)
{
    const auto fail = [error](const QString &why) {
        if (error) *error = why;
        return QByteArray();
    };
    const auto top = children(moovBytes, 0, moovBytes.size());
    if (!top || top->size() != 1 || top->front().type != "moov") return fail(QStringLiteral("Broken 'moov' box."));
    const Box moov = top->front();
    const auto traks = children(moovBytes, moov.bodyStart(), moov.end());
    if (!traks) return fail(QStringLiteral("Broken 'moov' box."));
    const Box *video = nullptr;
    for (const Box &trak : *traks)
        if (trak.type == "trak" && isVideoTrack(moovBytes, trak)) { video = &trak; break; }
    if (!video) return fail(QStringLiteral("No video track in the MP4 file."));
    if (hasSphericalBox(moovBytes, *video)) return moovBytes;
    const QByteArray box = metadataBox();
    const qint64 delta = box.size();
    QByteArray out = moovBytes;
    if (shiftOffsets && !shiftChunkOffsets(out, moov, delta))
        return fail(QStringLiteral("Cannot move the chunk offsets of the MP4 file."));
    growSize(out, *video, delta);
    growSize(out, moov, delta);
    out.insert(video->end(), box);
    return out;
}

// I box di primo livello: il moov, e se ci sono dati dopo di lui. Falso (con
// error) se non e' un MP4 o se ci sono dati da tutte e due le parti.
static bool locateMoov(const std::vector<Box> &top, Box *moov, bool *dataAfter, QString *error)
{
    const Box *m = find(top, "moov");
    if (!m) {
        if (error) *error = QStringLiteral("No 'moov' box in the MP4 file.");
        return false;
    }
    bool before = false, after = false;
    for (const Box &b : top) {
        if (b.type != "mdat") continue;
        (b.start < m->start ? before : after) = true;
    }
    if (before && after) {
        if (error) *error = QStringLiteral("Media data on both sides of the 'moov' box.");
        return false;
    }
    *moov = *m;
    *dataAfter = after;
    return true;
}

QByteArray injected(const QByteArray &mp4, QString *error)
{
    const auto top = children(mp4, 0, mp4.size());
    if (!top) {
        if (error) *error = QStringLiteral("Not an MP4 file (broken box sizes).");
        return QByteArray();
    }
    Box moov;
    bool dataAfter = false;
    if (!locateMoov(*top, &moov, &dataAfter, error)) return QByteArray();
    const QByteArray newMoov = injectedMoov(mp4.mid(moov.start, moov.size), dataAfter, error);
    if (newMoov.isEmpty()) return QByteArray();
    return mp4.left(moov.start) + newMoov + mp4.mid(moov.end());
}

bool inject(const QString &path, QString *error)
{
    const QString name = QFileInfo(path).fileName();
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("Cannot read %1.").arg(name);
        return false;
    }
    // I box di primo livello dalle sole intestazioni: il file puo' essere di
    // gigabyte, e in memoria va solo il moov.
    std::vector<Box> top;
    const qint64 fileSize = in.size();
    for (qint64 p = 0; p < fileSize;) {
        in.seek(p);
        const QByteArray h = in.read(16);
        if (h.size() < 8) break;
        Box b;
        b.start = p;
        b.header = 8;
        b.size = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(h.constData()));
        b.type = h.mid(4, 4);
        if (b.size == 1 && h.size() == 16) {
            b.header = 16;
            b.size = qint64(qFromBigEndian<quint64>(reinterpret_cast<const uchar *>(h.constData() + 8)));
        } else if (b.size == 0) {
            b.size = fileSize - p;
        }
        if (b.size < b.header || b.size > fileSize - p) {
            if (error) *error = QStringLiteral("Not an MP4 file (broken box sizes).");
            return false;
        }
        top.push_back(b);
        p += b.size;
    }
    Box moov;
    bool dataAfter = false;
    if (!locateMoov(top, &moov, &dataAfter, error)) return false;
    in.seek(moov.start);
    const QByteArray oldMoov = in.read(moov.size);
    const QByteArray newMoov = injectedMoov(oldMoov, dataAfter, error);
    if (newMoov.isEmpty()) return false;
    if (newMoov.size() == oldMoov.size()) return true;   // c'erano gia'

    // Prima un file accanto (QSaveFile), poi al posto del video: un errore lo
    // lascia com'era.
    QSaveFile save(path);
    if (!save.open(QIODevice::WriteOnly)) {
        if (error) *error = QStringLiteral("Cannot write %1.").arg(name);
        return false;
    }
    const auto copy = [&](qint64 from, qint64 to) {
        in.seek(from);
        for (qint64 p = from; p < to;) {
            const QByteArray chunk = in.read(std::min<qint64>(8 << 20, to - p));
            if (chunk.isEmpty() || save.write(chunk) != chunk.size()) return false;
            p += chunk.size();
        }
        return true;
    };
    const bool written = copy(0, moov.start) && save.write(newMoov) == newMoov.size() && copy(moov.end(), fileSize);
    in.close();   // prima del rename di commit (Windows non rinomina sopra un file aperto)
    if (!written || !save.commit()) {
        save.cancelWriting();
        if (error) *error = QStringLiteral("Cannot write %1.").arg(name);
        return false;
    }
    return true;
}

}
