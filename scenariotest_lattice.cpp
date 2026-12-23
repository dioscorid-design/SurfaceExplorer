// Scenari della GABBIA UNIFORME (il reticolo delle scene con Lines = Uniform;
// richiesta dell'utente, 2026-12-23): linee della stessa larghezza a ogni
// distanza, come i fasci delle cellule fotoelettriche. Da sola:
// --scenario-only lattice-uniform.
#include "scenariotest.h"

#include "mainwindow.h"
#include "mainwindow_p.h"
#include "ui_mainwindow.h"
#include "glwidget.h"
#include "presetserializer.h"

#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <algorithm>
#include <cmath>

void ScenarioTest::runUniformLatticeScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    using Space = MainWindow::SceneSpace;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== La gabbia uniforme: il reticolo con le linee larghe uguali a ogni distanza (R3, H3, S3) =="));

    const auto grab = [&](const QString &file) {
        gl->update();
        wait(250);
        const QImage img = gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
        if (!file.isEmpty()) img.save(m_outDir + QLatin1Char('/') + file + QStringLiteral(".png"));
        return img;
    };
    // LE LARGHEZZE DELLE LINEE sulla riga di mezzo dell'immagine. Con la camera
    // al centro di una cella, che guarda lungo un asse, quella riga taglia solo
    // spigoli verticali (il piano y = 0 e' di simmetria e non e' una parete):
    // la lunghezza di ogni tratto di pixel cambiati e' la larghezza di una linea,
    // o di piu' linee sovrapposte.
    const auto widths = [](const QImage &on, const QImage &off) {
        std::vector<int> runs;
        if (on.size() != off.size() || on.isNull()) return runs;
        const int y = on.height() / 2;
        int run = 0;
        for (int x = 0; x <= on.width(); ++x) {
            bool hit = false;
            if (x < on.width()) {
                const QRgb a = on.pixel(x, y), b = off.pixel(x, y);
                hit = std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b)) + std::abs(qBlue(a) - qBlue(b)) > 40;
            }
            if (hit) ++run;
            else {
                if (run > 0) runs.push_back(run);
                run = 0;
            }
        }
        std::sort(runs.begin(), runs.end());
        return runs;
    };
    const auto text = [](const std::vector<int> &runs) {
        QStringList l;
        for (size_t k = 0; k < runs.size() && k < 24; ++k) l << QString::number(runs[k]);
        return QStringLiteral("%1 tratti: %2").arg(runs.size()).arg(l.join(QLatin1Char(' ')));
    };
    const auto choose = [&](int row) {
        m_mw->m_latticeLines->setCurrentIndex(row);
        emit m_mw->m_latticeLines->activated(row);
    };
    const auto projection = [&](int mode) {
        gl->setProjectionMode(mode);
        m_mw->updateProjectionButtonText();
    };
    const auto newScene = [&](Space space) {
        m_discardOnPrompt = true;
        m_mw->onNewSceneClicked();
        wait(200);
        m_mw->startScene(space);
        wait(300);
        m_discardOnPrompt = false;
        gl->stopAllTimers();
    };

    struct Case { Space space; const char *name; };
    for (const Case &c : { Case{ Space::Space3D, "r3" }, Case{ Space::SpaceH3, "h3" }, Case{ Space::SpaceS3, "s3" } }) {
        const QString name = QString::fromLatin1(c.name);
        newScene(c.space);
        if (c.space == Space::SpaceS3) {
            gl->setSphericalFogDensity(0.0);
            gl->setSphericalLatticeSubdivisions(5);
        }
        const QColor color(255, 160, 40);
        gl->setSceneLatticeColor(color);
        m_mw->m_latticeCheck->setChecked(true);
        const bool startsInPerspective = !gl->sceneLatticeUniform() && m_mw->m_latticeLines->currentIndex() == 0
                                         && m_mw->m_latticeLinesRow->isEnabled();
        // La camera al centro di una cella: in R3 a un lato dal centro della
        // scena, negli spazi curvi nel centro.
        if (c.space == Space::Space3D) {
            gl->setFlatLatticeSide(2.0);
            gl->setCameraPos(QVector3D(0.0f, 0.0f, 2.0f));
        } else {
            gl->setCurvedCamera(Space4::Matrix::identity());
        }
        m_mw->m_latticeThickness->setValue(13);
        m_mw->m_latticeCheck->setChecked(false);
        const QImage off = grab(QString());
        m_mw->m_latticeCheck->setChecked(true);
        const std::vector<int> tubes = widths(grab(name + QStringLiteral("-perspective")), off);
        choose(1);
        const QImage on = grab(name + QStringLiteral("-uniform"));
        const std::vector<int> lines = widths(on, off);
        const double expected = 2.0 * gl->uniformLatticePixelRadius(on.size());
        // Un tratto piu' largo sono due linee vicine; uno piu' stretto non c'e'.
        const auto same = std::count_if(lines.begin(), lines.end(), [&](int w) { return std::abs(w - expected) <= 1.5; });
        check(startsInPerspective && same >= 4 && double(lines.front()) >= expected - 1.5,
              QStringLiteral("%1: linee uniformi larghe %2 pixel a ogni distanza (%3)")
                  .arg(name).arg(expected, 0, 'f', 1).arg(text(lines)));
        // In S3 di meno: oltre un quarto di giro le cose tornano a ingrandirsi.
        check(tubes.size() >= 4 && 2 * tubes.back() >= 3 * tubes.front(),
              QStringLiteral("%1: in prospettiva invece la larghezza cambia con la distanza (%2)").arg(name, text(tubes)));
        // LE LINEE SPESSE SONO TONDE (segnalazione dell'utente, 2026-12-23: da
        // spesse erano piatte): in mezzo il colore scelto, verso i bordi piu'
        // scuro. Sulle linee isolate della riga.
        {
            m_mw->m_latticeThickness->setValue(60);
            const QImage thick = grab(name + QStringLiteral("-uniform-thick"));
            const int y = thick.height() / 2;
            const int wanted = int(std::lround(2.0 * gl->uniformLatticePixelRadius(thick.size())));
            const auto lit = [&](int x) {
                const QRgb a = thick.pixel(x, y), b = off.pixel(x, y);
                return std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b)) + std::abs(qBlue(a) - qBlue(b)) > 40;
            };
            int start = -1, round = 0, seen = 0;
            QString profile;
            for (int x = 0; x < thick.width(); ++x) {
                if (lit(x)) {
                    if (start < 0) start = x;
                    continue;
                }
                if (start > 0 && std::abs(x - start - wanted) <= 3) {
                    const int w = x - start;
                    const auto red = [&](double at) { return qRed(thick.pixel(start + int(at * w), y)); };
                    // Quelle che sfumano in lontananza no: il loro rosso e' misto al fondo.
                    if (red(0.5) < 250) {
                        start = -1;
                        continue;
                    }
                    ++seen;
                    if (red(0.25) < red(0.5) && red(0.75) < red(0.5) && red(0.08) < red(0.25) - 15
                        && red(0.92) < red(0.75) - 15)
                        ++round;
                    if (profile.isEmpty())
                        profile = QStringLiteral("%1 %2 %3 %4 %5").arg(red(0.08)).arg(red(0.25)).arg(red(0.5)).arg(red(0.75)).arg(red(0.92));
                }
                start = -1;
            }
            check(seen >= 2 && round == seen,
                  QStringLiteral("%1: spesse %2 pixel le linee sono tonde, chiare in mezzo e scure ai bordi (%3 su %4; rosso %5)")
                      .arg(name).arg(wanted).arg(round).arg(seen).arg(profile));
            m_mw->m_latticeThickness->setValue(13);
        }

        // Le altre proiezioni: si disegna, e le linee non sono i tubi.
        for (const int mode : { int(GLWidget::Ortho4D), int(GLWidget::PerspectiveWide4D) }) {
            projection(mode);
            choose(0);
            const QImage a = grab(name + QStringLiteral("-projection-%1-perspective").arg(mode));
            choose(1);
            const QImage b = grab(name + QStringLiteral("-projection-%1-uniform").arg(mode));
            int changed = 0;
            for (int y = 0; y < b.height(); y += 2)
                for (int x = 0; x < b.width(); x += 2)
                    if (a.pixel(x, y) != b.pixel(x, y)) ++changed;
            check(changed > 500, QStringLiteral("%1, proiezione %2: la gabbia uniforme si disegna (%3 pixel diversi dai tubi)")
                                     .arg(name).arg(mode).arg(changed));
        }
        projection(GLWidget::Perspective4D);

        // UN'IMMAGINE PIU' GRANDE E' LO SCHERMO IN GRANDE: linee larghe il doppio.
        {
            const QSize big = on.size() * 2;
            gl->beginHiResCapture(big.width(), big.height());
            wait(200);
            const QImage large = gl->getFrameForVideo(big.width(), big.height(), true).convertToFormat(QImage::Format_RGB32);
            m_mw->m_latticeCheck->setChecked(false);
            wait(100);
            const QImage largeOff = gl->getFrameForVideo(big.width(), big.height(), true).convertToFormat(QImage::Format_RGB32);
            gl->endHiResCapture();
            m_mw->m_latticeCheck->setChecked(true);
            wait(200);
            const std::vector<int> wide = widths(large, largeOff);
            const auto doubled = std::count_if(wide.begin(), wide.end(), [&](int w) { return std::abs(w - 2.0 * expected) <= 2.0; });
            check(large.size() == big && doubled >= 4,
                  QStringLiteral("%1: in un'uscita di %2 x %3 le linee sono larghe il doppio, %4 (%5)")
                      .arg(name).arg(large.width()).arg(large.height()).arg(2.0 * expected, 0, 'f', 1).arg(text(wide)));
        }

        // Save e riapertura; coi tubi la chiave non c'e', e il file e' quello di prima.
        PresetSerializer::MotionRunState run;
        const auto block = [&](const QJsonObject &json) {
            return json.value(c.space == Space::Space3D ? QStringLiteral("r3") : name).toObject();
        };
        const QJsonObject json = m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Uniform Lattice"), run, false);
        choose(0);
        const QJsonObject plain = m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Uniform Lattice"), run, false);
        const QString path = m_outDir + QStringLiteral("/lattice-uniform-") + name + QStringLiteral(".json");
        QFile f(path);
        const bool written = f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(json).toJson()) > 0;
        f.close();
        m_mw->markWholeSceneClean();
        const bool loaded = written && m_mw->loadSceneFile(path);
        wait(500);
        check(loaded && block(json).value(QStringLiteral("latticeUniform")).toBool()
                  && !block(plain).contains(QStringLiteral("latticeUniform")) && block(plain).contains(QStringLiteral("lattice"))
                  && gl->sceneLatticeUniform() && m_mw->m_latticeLines->currentIndex() == 1 && !m_mw->hasUnsavedWork(),
              QStringLiteral("%1: salvata e riaperta la gabbia e' uniforme; coi tubi la chiave non si scrive").arg(name));
    }

    // Il cambio di spazio la porta con se'; una scena nuova riparte dai tubi.
    m_mw->switchSceneSpace(Space::SpaceH3);
    wait(300);
    const bool inH3 = gl->hyperbolicSpace() && gl->sceneLatticeUniform();
    m_mw->switchSceneSpace(Space::Space3D);
    wait(300);
    check(inH3 && gl->sceneLatticeUniform() && m_mw->m_latticeLines->currentIndex() == 1,
          QStringLiteral("S3 -> H3 -> R3: la gabbia resta uniforme"));
    newScene(Space::Space3D);
    check(!gl->sceneLatticeUniform() && m_mw->m_latticeLines->currentIndex() == 0 && !m_mw->m_latticeLinesRow->isEnabled(),
          QStringLiteral("scena nuova: di nuovo in prospettiva, riga spenta col reticolo"));
}
