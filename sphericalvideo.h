#ifndef SPHERICALVIDEO_H
#define SPHERICALVIDEO_H

#include <QByteArray>
#include <QString>

// IL VIDEO 360 DEL PANORAMA (decisione dell'utente, 2026-12-10): nel Panorama
// il REC offre i formati 360 a 2:1 (VideoRecorder), dove il fotogramma e'
// esattamente tutta la sfera delle direzioni, equirettangolare
// (GLWidget::setPanorama360Capture). Perche' YouTube e i visori lo mostrino
// navigabile, il file MP4 finito riceve i METADATI SFERICI, qui: la versione 1
// delle specifiche di Google (Spherical Video RFC), un box 'uuid' con l'XML
// GSpherical in fondo al 'trak' del video. La stessa scrittura per ogni
// encoder (AVFoundation su macOS e iOS, ffmpeg sugli altri): il file e' gia'
// chiuso, e si riscrive.
// Il box allunga il 'moov': se il 'moov' sta prima dei dati ('mdat', file
// pronto per lo streaming) gli indirizzi dei blocchi del video e dell'audio
// ('stco', 'co64') scorrono della stessa misura.
namespace SphericalVideo {

// Il box dei metadati (uuid + XML), da solo.
QByteArray metadataBox();

// Il file MP4 in memoria con i metadati nel trak del video. Vuoto (con error)
// se la struttura non si riconosce: nessun 'moov', nessun trak video, box
// rotti. Un file che li ha gia' torna uguale.
QByteArray injected(const QByteArray &mp4, QString *error = nullptr);

// Lo stesso sul file, riscritto al suo posto (prima in un file accanto, poi
// rinominato: un errore lascia il video com'era).
bool inject(const QString &path, QString *error = nullptr);

// Il file ha i metadati sferici nel trak del video?
bool hasMetadata(const QByteArray &mp4);

}

#endif // SPHERICALVIDEO_H
