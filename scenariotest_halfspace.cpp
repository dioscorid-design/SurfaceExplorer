// Scenari del SEMISPAZIO DI H3 (Projection, il terzo posto nelle scene H3;
// decisione dell'utente, 2026-12-10): il modello del semispazio superiore di
// Poincare' visto da sopra, di sbieco (GLWidget::halfSpaceProjection). Da sola:
// --scenario-only half-space.
#include "scenariotest.h"

#include "imagecapture.h"
#include "mainwindow.h"
#include "mainwindow_p.h"
#include "ui_mainwindow.h"
#include "glwidget.h"

#include <QImage>
#include <cmath>

void ScenarioTest::runHalfSpaceScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    using Space = MainWindow::SceneSpace;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Semispazio di H3: il terzo posto di Projection nelle scene H3 (il modello del "
                                  "semispazio superiore, visto da sopra di sbieco) =="));
    const QString torusPath = shapePath(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"));
    const QString rmPath = shapePath(QStringLiteral("surfaces/Implicit/3D/Sphere.json"));
    const QString meshSpherePath = shapePath(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json"));
    if (torusPath.isEmpty() || rmPath.isEmpty() || meshSpherePath.isEmpty()) {
        check(false, QStringLiteral("toro, sfera implicita e sfera parametrica nella libreria"));
        return;
    }
    const auto shot = [&](const QString &file) {
        gl->update();
        wait(300);
        const QImage img = gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
        img.save(m_outDir + QLatin1Char('/') + file + QStringLiteral(".png"));
        return img;
    };
    // Il riquadro dei pixel di un colore (quello che domina).
    enum class Hue { Green, Blue, Red };
    const auto blob = [](const QImage &img, Hue hue) {
        QRect r;
        for (int y = 0; y < img.height(); ++y) {
            const QRgb *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                const int R = qRed(line[x]), G = qGreen(line[x]), B = qBlue(line[x]);
                const bool hit = hue == Hue::Green ? G > R + 40 && G > B + 40
                               : hue == Hue::Blue  ? B > R + 50 && B > G + 30
                                                   : R > G + 50 && R > B + 50;
                if (hit) r = r.united(QRect(x, y, 1, 1));
            }
        }
        return r;
    };
    const auto rectText = [](const QRect &r) {
        return r.isEmpty() ? QStringLiteral("vuoto")
                           : QStringLiteral("x %1..%2, y %3..%4").arg(r.left()).arg(r.right()).arg(r.top()).arg(r.bottom());
    };
    const auto projection = [&](int mode) {
        gl->setProjectionMode(mode);
        m_mw->updateProjectionButtonText();
    };

    // La scena: il toro (verde) nel centro, la sfera in ray marching (blu)
    // accanto, la sfera parametrica (rossa) lontana.
    m_discardOnPrompt = true;
    m_mw->onNewSceneClicked();
    wait(300);
    m_discardOnPrompt = false;
    m_mw->startScene(Space::SpaceH3);
    m_mw->addShapeToScene(torusPath);
    m_mw->addShapeToScene(rmPath);
    m_mw->addShapeToScene(meshSpherePath);
    wait(800);
    gl->stopAllTimers();
    if (gl->objectCount() != 4) {
        check(false, QStringLiteral("scena H3 con tre oggetti (%1)").arg(gl->objectCount()));
        return;
    }
    const QVector3D far(0.0f, 0.0f, -60.0f);
    const QVector3D side(2.5f, 0.0f, 0.0f);
    m_mw->selectSceneObject(1);
    gl->setObjectPosition(QVector3D());
    gl->setColor(0.2f, 0.9f, 0.2f);
    m_mw->selectSceneObject(2);
    gl->setObjectPosition(side);
    gl->setColor(0.2f, 0.3f, 1.0f);
    m_mw->selectSceneObject(3);
    gl->setObjectPosition(far);
    gl->setColor(1.0f, 0.2f, 0.15f);
    m_mw->selectSceneObject(0);
    wait(300);

    // IL TASTO: Perspective, Half-space, Orthogonal.
    projection(GLWidget::Perspective4D);
    m_mw->toggleProjection();
    {
        const QString label = m_mw->m_btnProjection->text();
        check(gl->curvedView() == GLWidget::CurvedView::HalfSpace && gl->hyperbolicOutsideView()
                  && label == QLatin1String("Half-space")
                  && m_mw->m_btnProjection->toolTip().contains(QLatin1String("upper half-space")),
              QStringLiteral("scena H3: dopo Perspective il tasto dice Half-space (\"%1\"), la vista e' quella del "
                             "semispazio, il tooltip la spiega").arg(label));
    }

    // DA ORTHOGONAL AL SEMISPAZIO cio' che sta al centro resta al centro,
    // grande uguale in larghezza (halfSpaceWindow: il fattore conforme, esatto
    // nel centro: il toro piccolo, un quinto).
    m_mw->selectSceneObject(1);
    gl->setObjectScale(0.2f);
    m_mw->selectSceneObject(0);
    projection(GLWidget::Ortho4D);
    const QImage orthoSmall = shot(QStringLiteral("halfspace-ortho-small"));
    projection(GLWidget::PerspectiveWide4D);
    const QImage halfSmall = shot(QStringLiteral("halfspace-view-small"));
    m_mw->selectSceneObject(1);
    gl->setObjectScale(1.0f);
    m_mw->selectSceneObject(0);
    projection(GLWidget::Ortho4D);
    shot(QStringLiteral("halfspace-ortho"));
    projection(GLWidget::PerspectiveWide4D);
    const QImage half = shot(QStringLiteral("halfspace-view"));
    const int W = half.width(), H = half.height();
    {
        const QImage &ortho = orthoSmall;
        const QRect a = blob(ortho, Hue::Green), b = blob(halfSmall, Hue::Green);
        const double ax = (a.left() + a.right() + 1) / 2.0, bx = (b.left() + b.right() + 1) / 2.0;
        const double by = (b.top() + b.bottom() + 1) / 2.0;
        check(!a.isEmpty() && !b.isEmpty() && std::abs(ax - W / 2.0) < 4.0 && std::abs(bx - W / 2.0) < 4.0
                  && std::abs(by - H / 2.0) < 0.05 * H && std::abs(double(b.width()) / a.width() - 1.0) < 0.03,
              QStringLiteral("dall'Orthogonal al semispazio il toro piccolo nel centro resta al centro (%1 -> %2), largo "
                             "uguale (x%3)")
                  .arg(rectText(a), rectText(b)).arg(double(b.width()) / std::max(1, a.width()), 0, 'f', 3));
    }

    // IL RAY MARCHING COME LE MESH: la sfera implicita e la parametrica (raggio
    // 1 tutte e due) nello stesso posto danno la stessa sagoma; l'altra
    // lontana, fuori dalla vista.
    {
        const QRect rm = blob(half, Hue::Blue);
        m_mw->selectSceneObject(2);
        gl->setObjectPosition(far);
        m_mw->selectSceneObject(3);
        gl->setObjectPosition(side);
        m_mw->selectSceneObject(0);
        const QImage swapped = shot(QStringLiteral("halfspace-mesh-sphere"));
        const QRect mesh = blob(swapped, Hue::Red);
        const auto close = [](int a, int b) { return std::abs(a - b) <= 2; };
        check(!rm.isEmpty() && !mesh.isEmpty() && close(rm.left(), mesh.left()) && close(rm.right(), mesh.right())
                  && close(rm.top(), mesh.top()) && close(rm.bottom(), mesh.bottom()),
              QStringLiteral("nel semispazio la sfera in ray marching (%1) e quella parametrica (%2) nello stesso "
                             "posto coincidono")
                  .arg(rectText(rm), rectText(mesh)));
        m_mw->selectSceneObject(3);
        gl->setObjectPosition(far);
        m_mw->selectSceneObject(2);
        gl->setObjectPosition(side);
        m_mw->selectSceneObject(0);
    }

    // IL CIELO E' IL PAVIMENTO: con un'immagine di sfondo il semispazio non
    // lascia fondo scoperto (il pavimento riempie la vista), la palla si'.
    {
        m_mw->ui->radioBackground->click();
        wait(200);
        selectTexture(QStringLiteral("textures/Images/14.png"));
        m_mw->ui->radioSurface->click();
        wait(300);
        const QRgb bg = QColor::fromRgbF(gl->m_bgColor.x(), gl->m_bgColor.y(), gl->m_bgColor.z()).rgb();
        const auto bare = [&](const QImage &img) {
            int n = 0, all = 0;
            for (int y = 0; y < img.height(); y += 6)
                for (int x = 0; x < img.width(); x += 6) {
                    ++all;
                    const QRgb c = img.pixel(x, y);
                    if (std::abs(qRed(c) - qRed(bg)) + std::abs(qGreen(c) - qGreen(bg)) + std::abs(qBlue(c) - qBlue(bg)) < 6)
                        ++n;
                }
            return all > 0 ? double(n) / all : 1.0;
        };
        projection(GLWidget::Ortho4D);
        const double inBall = bare(shot(QStringLiteral("halfspace-sky-ortho")));
        projection(GLWidget::PerspectiveWide4D);
        const double onFloor = bare(shot(QStringLiteral("halfspace-sky-floor")));
        check(gl->isBackgroundTextureEnabled() && inBall > 0.2 && onFloor < 0.01,
              QStringLiteral("il cielo nel semispazio e' il pavimento: fondo scoperto %1% (nella palla %2%)")
                  .arg(100.0 * onFloor, 0, 'f', 2).arg(100.0 * inBall, 0, 'f', 1));
    }

    // I GESTI: l'oggetto trascinato resta sotto il puntatore; la scena scorre
    // col suo centro che segue il puntatore (passando dalla palla: di poco).
    {
        m_mw->selectSceneObject(1);
        QPointF a, b;
        const bool aOk = gl->objectScreenPoint(1, &a);
        const bool moved = gl->dragObjectOnScreen(40.0f, -30.0f);
        const bool bOk = gl->objectScreenPoint(1, &b);
        check(aOk && bOk && moved && std::abs(b.x() - a.x() - 40.0) < 1.0 && std::abs(b.y() - a.y() + 30.0) < 1.0,
              QStringLiteral("semispazio: il toro trascinato di (40, -30) pixel va sotto il puntatore (%1, %2)")
                  .arg(b.x() - a.x(), 0, 'f', 2).arg(b.y() - a.y(), 0, 'f', 2));
        gl->setObjectPosition(QVector3D());
        m_mw->selectSceneObject(0);
        QPointF c0, c1;
        const bool c0Ok = gl->sceneCentreScreenPoint(&c0);
        const bool panned = gl->dragSceneOnScreen(30.0f, 20.0f);
        shot(QStringLiteral("halfspace-panned"));   // la proiezione nuova la fa il disegno
        const bool c1Ok = gl->sceneCentreScreenPoint(&c1);
        const double dx = c1.x() - c0.x(), dy = c1.y() - c0.y();
        check(panned && c0Ok && c1Ok && std::abs(dx - 30.0) < 4.5 && std::abs(dy - 20.0) < 3.0,
              QStringLiteral("semispazio: la scena trascinata di (30, 20) pixel, il centro la segue (%1, %2)")
                  .arg(dx, 0, 'f', 2).arg(dy, 0, 'f', 2));
        gl->dragSceneOnScreen(-30.0f, -20.0f);
        shot(QStringLiteral("halfspace-pan-back"));
    }

    // LE IMMAGINI sono il pezzo della vista sotto il riquadro, al centro e
    // trascinato, piu' larghe e piu' strette della vista: mesh, ray marching,
    // reticolo e pavimento.
    m_mw->m_latticeCheck->setChecked(true);
    {
        const QImage screen = shot(QStringLiteral("halfspace-capture-view"));
        const double dpr = double(screen.width()) / double(std::max(1, gl->width()));
        QStringList report;
        bool good = true;
        const struct { double ratio; QPointF position; const char *name; } frames[] = {
            { 4.0, QPointF(), "band" },
            { 4.0, QPointF(0.0, -0.6), "band-high" },
            { 0.6, QPointF(), "narrow" },
            { 0.6, QPointF(0.7, 0.0), "narrow-right" },
        };
        for (const auto &f : frames) {
            const QSize size = ImageCapture::sizeFor(f.ratio, 1200);
            QString e;
            const QImage cap = ImageCapture::render(gl, size, f.ratio, &e, 1.0, f.position);
            const QRect r = ImageCapture::guideRect(gl->size(), f.ratio, f.position);
            const QImage crop = screen.copy(QRect(int(std::lround(r.x() * dpr)), int(std::lround(r.y() * dpr)),
                                                  int(std::lround(r.width() * dpr)), int(std::lround(r.height() * dpr))))
                                    .scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            double diff = 255.0;
            if (!cap.isNull() && cap.size() == crop.size()) {
                const QImage c = cap.convertToFormat(QImage::Format_RGB32);
                qint64 sum = 0;
                for (int y = 0; y < c.height(); ++y)
                    for (int x = 0; x < c.width(); ++x) {
                        const QRgb p = c.pixel(x, y), q = crop.pixel(x, y);
                        sum += std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) + std::abs(qBlue(p) - qBlue(q));
                    }
                diff = double(sum) / (3.0 * double(c.width()) * double(c.height()));
            }
            cap.save(m_outDir + QStringLiteral("/halfspace-capture-%1.png").arg(QLatin1String(f.name)));
            crop.save(m_outDir + QStringLiteral("/halfspace-capture-%1-screen.png").arg(QLatin1String(f.name)));
            good = good && !cap.isNull() && diff < 8.0;
            report << QStringLiteral("%1 %2").arg(QLatin1String(f.name)).arg(diff, 0, 'f', 2)
                          + (e.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(e));
        }
        check(good && gl->m_captureShift.isNull(),
              QStringLiteral("semispazio, immagini: ognuna e' il pezzo della vista sotto il riquadro (differenza media "
                             "per canale: %1)").arg(report.join(QStringLiteral(", "))));
    }

    // IL VOLUME: gas e stelle (Corona Glow and Stars, dal ramo Volumes), acceso
    // dal suo codice (i gesti della Library li prova scene-volume): compila e
    // cambia l'immagine.
    {
        QString volumeCode;
        for (const LibraryItem &it : m_mw->m_libraryManager.m_textures)
            if (it.isVolume && it.name == QLatin1String("Corona Glow and Stars"))
                volumeCode = it.textureCode.isEmpty() ? it.scriptCode : it.textureCode;
        const QImage before = shot(QStringLiteral("halfspace-volume-off"));
        gl->setVolumeCode(volumeCode);
        gl->setVolumeEnabled(true);
        const QImage after = shot(QStringLiteral("halfspace-volume-on"));
        int changed = 0;
        for (int y = 0; y < after.height(); y += 8)
            for (int x = 0; x < after.width(); x += 8)
                if (after.pixel(x, y) != before.pixel(x, y)) ++changed;
        check(!volumeCode.isEmpty() && gl->volumeShown() && gl->volumeError().isEmpty() && changed > 1000,
              QStringLiteral("semispazio col volume: compila e si disegna (%1 punti cambiati) %2")
                  .arg(changed).arg(gl->volumeError()));
        gl->setVolumeEnabled(false);
    }

    // DRIVE dal semispazio vola in prospettiva, e spento torna al semispazio.
    {
        m_mw->m_btnDrive->click();
        wait(200);
        const bool inside = m_mw->driveRunning() && gl->projectionMode == GLWidget::Perspective4D;
        m_mw->stopDrive();
        wait(200);
        check(inside && gl->hyperbolicHalfSpaceView() && m_mw->m_btnProjection->text() == QLatin1String("Half-space"),
              QStringLiteral("DRIVE dal semispazio: in volo la prospettiva (%1), spento di nuovo il semispazio (%2)")
                  .arg(inside).arg(gl->hyperbolicHalfSpaceView()));
    }
    m_mw->m_latticeCheck->setChecked(false);
    projection(GLWidget::Perspective4D);
}
