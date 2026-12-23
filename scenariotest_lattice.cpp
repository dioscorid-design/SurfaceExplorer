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

// IL RETICOLO DELLE SCENE 4D (richiesta dell'utente, 2026-12-23): un ipercubo
// diviso in celle, nelle tre proiezioni 4D, coi tubi e con la gabbia uniforme.
void ScenarioTest::runHyperLatticeScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    using Space = MainWindow::SceneSpace;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Il reticolo delle scene 4D: un ipercubo diviso in celle =="));

    const auto grab = [&](const QString &file) {
        gl->update();
        wait(200);
        const QImage img = gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
        if (!file.isEmpty()) img.save(m_outDir + QStringLiteral("/lattice-4d-") + file + QStringLiteral(".png"));
        return img;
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
    const auto lit = [](const QImage &on, const QImage &off, int x, int y) {
        if (!on.rect().contains(x, y)) return false;
        const QRgb a = on.pixel(x, y), b = off.pixel(x, y);
        return std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b)) + std::abs(qBlue(a) - qBlue(b)) > 40;
    };
    const auto litCount = [&](const QImage &on, const QImage &off) {
        int count = 0;
        for (int y = 0; y < on.height(); y += 2)
            for (int x = 0; x < on.width(); x += 2) count += lit(on, off, x, y) ? 1 : 0;
        return count;
    };
    // DOVE DEVE STARE UN PUNTO DELL'IPERCUBO sullo schermo: le rotazioni e le
    // proiezioni delle mesh (surface.vert) riscritte qui, poi la camera. false:
    // tagliato o sfumato (ingrandito troppo), o fuori dallo schermo.
    const auto onScreen = [&](QVector4D p, const QSize &size, QPointF *at) {
        const QVector3D a = gl->m_sceneRotation.angles4D + gl->viewRotation4D();
        for (int k = 0; k < 3; ++k) {
            const float c = std::cos(a[k]), s = std::sin(a[k]), x = p[k], w = p[3];
            p[k] = x * c + w * s;
            p[3] = -x * s + w * c;
        }
        QVector3D q = p.toVector3D();
        if (gl->projectionMode == GLWidget::Perspective4D) {
            const float d = gl->m_observerPos.w() - p.w();
            if (d <= 0.0f || gl->m_observerPos.w() / d > 7.0f) return false;
            const QVector3D o = gl->m_observerPos.toVector3D();
            q = o + (q - o) * (gl->m_observerPos.w() / d);
        } else if (gl->projectionMode == GLWidget::PerspectiveWide4D) {
            const float r = p.length(), w = p.w() / r;
            const float rad = std::sqrt((1.0f + w) / std::max(1.0f - w, 1.0e-6f));
            if (rad > 7.0f || q.length() < 1.0e-4f) return false;
            q = q.normalized() * (r * rad);
        }
        QMatrix4x4 m = gl->m_projection * gl->m_view;
        m.rotate(gl->m_sceneRotation.rotation);
        const QVector4D c = m * QVector4D(q, 1.0f);
        if (c.w() <= 0.05f) return false;
        *at = QPointF((0.5 + 0.5 * double(c.x() / c.w())) * size.width(), (0.5 - 0.5 * double(c.y() / c.w())) * size.height());
        return QRectF(4, 4, size.width() - 8, size.height() - 8).contains(*at);
    };
    // Lungo ogni spigolo, a un quarto, a meta' e a tre quarti.
    struct Sample { QPointF at; QPointF along; };
    const auto samples = [&](const QSize &size) {
        std::vector<Sample> list;
        const int n = gl->hyperLatticeParts();
        const float side = float(gl->hyperLatticeSide()) / n, half = 0.5f * float(gl->hyperLatticeSide());
        for (int code = 0; code < (n + 1) * (n + 1) * (n + 1) * (n + 1); ++code) {
            int at[4], rest = code;
            for (int &v : at) { v = rest % (n + 1); rest /= n + 1; }
            for (int k = 0; k < 4; ++k) {
                if (at[k] == n) continue;
                for (const float s : { 0.25f, 0.5f, 0.75f }) {
                    QVector4D p, q;
                    for (int j = 0; j < 4; ++j) p[j] = at[j] * side - half;
                    q = p;
                    p[k] += (s - 0.01f) * side;
                    q[k] += (s + 0.01f) * side;
                    QPointF a, b;
                    if (onScreen(p, size, &a) && onScreen(q, size, &b)) list.push_back({ 0.5 * (a + b), b - a });
                }
            }
        }
        return list;
    };

    newScene(Space::Space4D);
    check(!m_mw->m_latticePanel->isHidden() && !gl->sceneLattice() && m_mw->m_latticeCheck->text() == QStringLiteral("Lattice {4,3,3,4}")
              && !m_mw->m_latticeSideRow->isHidden() && !m_mw->m_latticeSideRow->isEnabled() && m_mw->m_latticeCellsRow->isHidden()
              && gl->hyperLatticeParts() == GLWidget::kHyperLatticeDefaultParts,
          QStringLiteral("scena 4D nuova: il pannello del reticolo, spento, con Size e senza Cells"));
    const QColor color(255, 160, 40);
    gl->setSceneLatticeColor(color);
    const QImage off = grab(QStringLiteral("off"));
    m_mw->m_latticeCheck->setChecked(true);
    const QImage first = grab(QStringLiteral("start"));
    check(litCount(first, off) > 2000 && gl->m_latticeDrawn == 216 && gl->m_latticeVerticesDrawn == 81,
          QStringLiteral("acceso: 216 spigoli e 81 vertici, si vede (%1 punti; camera a %2, osservatore a P = %3)")
              .arg(litCount(first, off)).arg(gl->m_cameraPos.length()).arg(gl->m_observerPos.w()));
    {
        QStringList counts;
        bool good = m_mw->m_latticeDensity->maximum() == GLWidget::kHyperLatticeMaxParts - 1;
        for (int n = 1; n <= GLWidget::kHyperLatticeMaxParts; ++n) {
            m_mw->m_latticeDensity->setValue(n - 1);
            grab(QStringLiteral("parts-%1").arg(n));
            good = good && gl->m_latticeDrawn == 4 * n * (n + 1) * (n + 1) * (n + 1)
                   && m_mw->m_latticeDensityValue->text() == QString::number(n);
            counts << QString::number(gl->m_latticeDrawn);
        }
        check(good, QStringLiteral("Density: da 1 a 4 parti, spigoli %1").arg(counts.join(QStringLiteral(", "))));
    }

    // NELLE TRE PROIEZIONI, scena girata in 4D e in 3D: ogni linea sta dove la
    // proiezione delle mesh la mette, coi tubi e con la gabbia uniforme, che ha
    // la stessa larghezza dappertutto.
    m_mw->m_latticeThickness->setValue(13);
    const struct { int mode; const char *name; } modes[] = { { GLWidget::Ortho4D, "orthogonal" },
                                                             { GLWidget::Perspective4D, "perspective" },
                                                             { GLWidget::PerspectiveWide4D, "stereographic" } };
    for (const auto &mode : modes) {
        projection(mode.mode);
        for (const int n : { 1, 2, 3 }) {
            const QString name = QStringLiteral("%1-%2").arg(QString::fromLatin1(mode.name)).arg(n);
            m_mw->m_latticeDensity->setValue(n - 1);
            gl->setSceneRotation({ QQuaternion::fromEulerAngles(20.0f, 30.0f, 0.0f), QVector3D(0.4f, 0.25f, -0.5f) });
            m_mw->m_latticeCheck->setChecked(false);
            const QImage none = grab(QString());
            m_mw->m_latticeCheck->setChecked(true);
            choose(0);
            const QImage tubes = grab(name + QStringLiteral("-tubes"));
            choose(1);
            const QImage lines = grab(name + QStringLiteral("-uniform"));
            const std::vector<Sample> list = samples(lines.size());
            const double width = 2.0 * gl->uniformLatticePixelRadius(lines.size());
            int onTubes = 0, onLines = 0, exact = 0, measured = 0;
            for (const Sample &s : list) {
                const int x = int(s.at.x()), y = int(s.at.y());
                const auto near = [&](const QImage &img) {
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx)
                            if (lit(img, none, x + dx, y + dy)) return true;
                    return false;
                };
                onTubes += near(tubes) ? 1 : 0;
                onLines += near(lines) ? 1 : 0;
                const double length = std::hypot(s.along.x(), s.along.y());
                if (length < 0.3) continue;   // di punta: non ha una larghezza
                const QPointF across(-s.along.y() / length, s.along.x() / length);
                double run = 0.0;
                for (const double sign : { -1.0, 1.0 })
                    for (double d = 0.0; d < 40.0; d += 0.25) {
                        const QPointF p = s.at + sign * d * across;
                        if (!lit(lines, none, int(p.x()), int(p.y()))) break;
                        run += 0.25;
                    }
                ++measured;
                exact += std::abs(run - width) <= 2.0 ? 1 : 0;
            }
            const int total = int(list.size());
            check(total >= 40 && onTubes >= 0.97 * total && onLines >= 0.97 * total,
                  QStringLiteral("%1: le linee stanno dove le mette la proiezione delle mesh (%2 punti, coi tubi %3, uniformi %4)")
                      .arg(name).arg(total).arg(onTubes).arg(onLines));
            // Dove due linee si incrociano la misura e' piu' larga: con molte celle succede spesso.
            check(measured > 0 && exact >= (n == 1 ? 0.75 : 0.4) * measured,
                  QStringLiteral("%1: la gabbia uniforme e' larga %2 pixel (%3 misure su %4)")
                      .arg(name).arg(width, 0, 'f', 1).arg(exact).arg(measured));
        }
    }
    choose(0);

    // DOVE LA PROIEZIONE VA ALL'INFINITO le linee si tagliano e sfumano: in
    // stereografica con le linee che passano per il polo (2 parti, scena
    // dritta), in prospettiva con l'osservatore dentro l'ipercubo.
    {
        gl->setSceneRotation({});
        m_mw->m_latticeDensity->setValue(1);
        projection(GLWidget::PerspectiveWide4D);
        const QImage pole = grab(QStringLiteral("pole-tubes"));
        // La camera d'avvio sta su una di quelle linee: attorno a lei sfuma, e
        // non copre lo schermo.
        const double covered = litCount(pole, off) / (0.25 * pole.width() * pole.height());
        const int atPole = gl->m_latticeDrawn, atPoleVertices = gl->m_latticeVerticesDrawn;
        projection(GLWidget::Perspective4D);
        const float observer = gl->m_observerPos.w();
        gl->setObserverPos4D(0.6f);
        const QImage inside = grab(QStringLiteral("observer-inside"));
        const int insideEdges = gl->m_latticeDrawn;
        gl->setObserverPos4D(observer);
        grab(QString());
        check(atPole == 215 && atPoleVertices == 80 && insideEdges > 100 && insideEdges < 216 && gl->m_latticeDrawn == 216
                  && litCount(inside, off) > 500 && covered > 0.02 && covered < 0.6,
              QStringLiteral("al polo manca lo spigolo che ci va (%1 spigoli, %2 vertici), la linea per la camera non copre lo "
                             "schermo (%3); osservatore dentro: %4 spigoli")
                  .arg(atPole).arg(atPoleVertices).arg(covered, 0, 'f', 2).arg(insideEdges));
    }

    // GIRA CON L'AMBIENTE in 4D, come gli oggetti, anche senza oggetti.
    {
        const QImage before = grab(QString());
        m_mw->selectSceneObject(0);
        gl->rotateSelected4D(0.3f, 0.0f, 0.0f);
        const QImage after = grab(QStringLiteral("turned"));
        check(std::abs(gl->sceneRotation().angles4D.x() - 0.3f) < 1.0e-5f && litCount(after, before) > 500,
              QStringLiteral("una rotazione 4D dell'ambiente gira il reticolo (%1 punti cambiati)").arg(litCount(after, before)));
    }

    // Size, spessore col suo tetto, Save e riapertura; spento la chiave non c'e'.
    {
        m_mw->m_latticeSide->setValue(MainWindow::latticeSliderFromSide(3.0));
        m_mw->m_latticeDensity->setValue(2);
        m_mw->m_latticeThickness->setValue(100);
        choose(1);
        const QVector3D turned = gl->sceneRotation().angles4D;
        const double side = gl->hyperLatticeSide();
        const bool capped = std::abs(gl->hyperLatticeTubeRadius() - 0.2 * side / 3.0) < 1.0e-9;
        grab(QStringLiteral("size-3-thick"));
        PresetSerializer::MotionRunState run;
        const QJsonObject json = m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Hypercube Lattice"), run, false);
        m_mw->m_latticeCheck->setChecked(false);
        const QJsonObject plain = m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Hypercube Lattice"), run, false);
        const QString path = m_outDir + QStringLiteral("/lattice-4d.json");
        QFile f(path);
        const bool written = f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(json).toJson()) > 0;
        f.close();
        newScene(Space::Space4D);
        const bool fresh = !gl->sceneLattice() && gl->hyperLatticeParts() == GLWidget::kHyperLatticeDefaultParts
                           && gl->hyperLatticeSide() == GLWidget::kHyperLatticeDefaultSide
                           && gl->sceneRotation().angles4D.isNull();
        m_mw->markWholeSceneClean();
        const bool loaded = written && m_mw->loadSceneFile(path);
        wait(500);
        grab(QStringLiteral("reopened"));
        check(std::abs(side - 3.0) < 0.05 && capped && fresh && loaded && !plain.contains(QStringLiteral("r4"))
                  && gl->sceneLattice() && gl->sceneLatticeUniform() && gl->hyperLatticeParts() == 3
                  && std::abs(gl->hyperLatticeSide() - side) < 1.0e-9 && gl->sceneLatticeColor() == color
                  && std::abs(gl->sceneLatticeThickness() - 0.5) < 1.0e-9 && gl->m_latticeDrawn == 768 && !m_mw->hasUnsavedWork()
                  && turned.length() > 0.1f && (gl->sceneRotation().angles4D - turned).length() < 1.0e-5f,
              QStringLiteral("Size %1, 3 parti, spessore col tetto, rotazione della scena: salvati e riaperti; spento la chiave r4 non c'e'; scena nuova coi default")
                  .arg(side, 0, 'f', 2));
    }
    newScene(Space::Space3D);
    m_mw->m_latticeCheck->setChecked(true);
    grab(QString());
    check(m_mw->m_latticeCheck->text() == QStringLiteral("Lattice {4,3,4}") && gl->m_latticeDrawn == gl->flatLatticeEdgeCount(),
          QStringLiteral("poi una scena R3: il suo reticolo di cubi"));
    {
        const QImage before = grab(QString());
        m_mw->selectSceneObject(0);
        gl->addObjectRotation(0.0f, 20.0f, 0.0f);
        const int changed = litCount(grab(QString()), before);
        check(changed > 500 && !gl->sceneRotation().rotation.isIdentity(),
              QStringLiteral("anche in R3 senza oggetti il reticolo gira con l'ambiente (%1 punti cambiati)").arg(changed));
    }
    m_mw->m_latticeCheck->setChecked(false);
}
