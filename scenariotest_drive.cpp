// scenariotest_drive.cpp - Gli scenari della guida libera: sezione "drive"
// di ScenarioTest, in un file suo.
#include "scenariotest.h"

#include "mainwindow.h"
#include "mainwindow_p.h"
#include "ui_mainwindow.h"
#include "glwidget.h"
#include "cameradrive.h"
#include "drivecollision.h"
#include "controlswindow.h"
#include "gamepad.h"
#include "librarymanager.h"
#include "presetserializer.h"

#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QDir>
#include <QDirIterator>
#include <QJsonArray>
#include <QJsonDocument>

#include <QCoreApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QTouchEvent>
#include <QWindow>
#include <QScopeGuard>
#include <QTextBrowser>
#include <QtGui/private/qeventpoint_p.h>
#include <cmath>
#include <functional>

bool ScenarioTest::buildDriveScene(const QString &rel)
{
    const QString path = shapePath(rel);
    const LibraryItem *d = m_mw->m_libraryManager.getSurfaceByPath(path);
    if (!d || d->name.isEmpty()) {
        check(false, QStringLiteral("buildDriveScene: %1 non e' nella libreria").arg(rel));
        return false;
    }
    // La scena che la accetta (MainWindow::addShapeToScene): il ray marching
    // solo in 3D; la P o un'altra geometria solo in 4D.
    const bool scene4D = !d->isImplicitMode
                         && (MainWindow::itemHasP(*d) || !MainWindow::itemGeometry(*d, path).isEmpty());
    if (!buildSceneOn(scene4D, rel)) return false;
    GLWidget *gl = m_mw->ui->glWidget;
    m_mw->selectSceneObject(1);
    gl->setObjectPosition(QVector3D());
    gl->setObjectScale(1.0f);
    gl->setNutationSpeed(0.0f);
    gl->setPrecessionSpeed(0.0f);
    gl->setSpinSpeed(0.0f);
    gl->setOmegaSpeed(0.0f);
    gl->setPhiSpeed(0.0f);
    gl->setPsiSpeed(0.0f);
    if (gl->isObjectRotating(1)) m_mw->onStopClicked();
    if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
    wait(300);
    return true;
}

void ScenarioTest::runDriveScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    Ui::MainWindow *ui = m_mw->ui;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Guida libera: DRIVE, comandi, volo registrato (RESET, cursore T, passo del REC), "
                                  "esclusivita' coi moti della camera, scene, H3, 4D =="));
    const QString kTorus = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json");
    const QString kSphere = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json");
    const QString kCoil = QStringLiteral("records/Paths/Parametric/Surfaces/Equations/S1xS1xS1/Cytherean Coil.json");
    CameraDrive *drive = m_mw->m_drive;
    if (!drive || !m_mw->m_btnDrive) {
        check(false, QStringLiteral("la guida non c'e' (m_drive o il tasto DRIVE mancano)"));
        return;
    }
    DriveControls &c = drive->controls();
    const float dt = 1.0f / 60.0f;
    // I passi dal vivo, a mano e senza attese: i tick del timer restano fuori.
    auto fly = [&](int frames) { for (int i = 0; i < frames; ++i) drive->advance(dt); };
    auto camPos = [&]() { return gl->cameraPlacement().column(3).toVector3D(); };
    auto camFront = [&]() { return -gl->cameraPlacement().column(2).toVector3D().normalized(); };
    auto camUp = [&]() { return gl->cameraPlacement().column(1).toVector3D().normalized(); };
    auto sendKey = [&](QEvent::Type type, int key, bool autoRepeat = false) {
        QKeyEvent e(type, key, Qt::NoModifier, QString(), autoRepeat);
        QCoreApplication::sendEvent(gl, &e);
    };

    // --- SUPERFICIE SOLA: NIENTE GUIDA (scelta dell'utente, 2026-12-04) --------
    // La guida vola solo nelle scene: con un preset solo il tasto e' spento, e
    // ne' lui ne' il triangolo del pad la accendono.
    if (!loadSurface(kTorus)) return;
    {
        const bool off = !m_mw->m_btnDrive->isEnabled();
        m_mw->m_btnDrive->click();
        m_mw->handleDrivePadButton(GamepadButton::Triangle);
        check(off && !m_mw->driveRunning() && !m_mw->driveOwnsCamera(),
              QStringLiteral("superficie sola (Torus): tasto DRIVE spento (%1), ne' lui ne' il triangolo del pad "
                             "accendono la guida").arg(off ? 1 : 0));
    }

    // --- UNA SCENA 3D COL TORO, FERMO -----------------------------------------
    // Selezionato l'ambiente: il RESET qui sotto e' di tutta la scena.
    if (!buildDriveScene(kTorus)) return;
    m_mw->selectSceneObject(0);
    check(m_mw->m_btnDrive->isEnabled() && !m_mw->driveRunning() && !m_mw->driveOwnsCamera()
              && m_mw->m_btnDrive->text() == QLatin1String("DRIVE"),
          QStringLiteral("scena col toro: tasto DRIVE acceso, guida spenta"));
    const bool cleanBefore = !m_mw->hasUnsavedWork();
    const QVector3D p0 = camPos();
    const QVector3D f0 = camFront();
    const QVector3D u0 = camUp();
    const float t0 = gl->sceneTime();
    m_mw->m_btnDrive->click();
    check(m_mw->driveRunning() && drive->hasTrack() && m_mw->m_btnDrive->text() == QLatin1String("STOP DRIVE")
              && !ui->btnForward->isEnabled() && m_mw->m_driveHud && m_mw->m_driveHud->isVisible()
              && gl->m_driveCamera && (camPos() - p0).length() < 1e-4f,
          QStringLiteral("DRIVE: guida accesa dalla camera di adesso, tasti a scatto del dock 3D spenti, indicatore "
                         "sulla vista, piani near/far della guida"));
    // In R3 in volo la proiezione resta libera (sono tutte viste dalla camera; il
    // Panorama e' il volo a 360 gradi); la si rimette com'era.
    {
        const int before = gl->projectionMode;
        const bool enabled = m_mw->m_btnProjection->isEnabled();
        for (int k = 0; k < 3 && gl->projectionMode != GLWidget::PerspectiveWide4D; ++k) m_mw->toggleProjection();
        const bool panorama = gl->panoramaView();
        for (int k = 0; k < 3 && gl->projectionMode != before; ++k) m_mw->toggleProjection();
        check(enabled && panorama && gl->projectionMode == before,
              QStringLiteral("scena R3, in volo: il tasto Projection resta acceso (%1) e porta al Panorama (%2)")
                  .arg(enabled ? 1 : 0).arg(panorama ? 1 : 0));
    }

    // I comandi: tasti e mouse arrivano ai comandi della guida.
    sendKey(QEvent::KeyPress, Qt::Key_W);
    const bool wDown = c.throttleUp;
    sendKey(QEvent::KeyRelease, Qt::Key_W, /*autoRepeat=*/true);
    const bool repeatKept = c.throttleUp;
    sendKey(QEvent::KeyRelease, Qt::Key_W);
    sendKey(QEvent::KeyPress, Qt::Key_Z);
    const bool zDown = c.wMinus;
    sendKey(QEvent::KeyRelease, Qt::Key_Z);
    check(wDown && repeatKept && !c.throttleUp && zDown && !c.wMinus,
          QStringLiteral("tasti: W premuto, la ripetizione automatica non lo rilascia, il rilascio si'; Z verso W"));
    {
        const QPointF a(gl->width() / 2.0, gl->height() / 2.0), b = a + QPointF(100.0, -50.0);
        QMouseEvent press(QEvent::MouseButtonPress, a, gl->mapToGlobal(a), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(gl, &press);
        QMouseEvent move(QEvent::MouseMove, b, gl->mapToGlobal(b), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(gl, &move);
        const float sx = c.stickX, sy = c.stickY;
        const bool stick = c.stick && std::abs(sx - 96.0f / 196.0f) < 1e-3f && std::abs(sy + 46.0f / 196.0f) < 1e-3f;
        QMouseEvent release(QEvent::MouseButtonRelease, b, gl->mapToGlobal(b), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(gl, &release);
        QWheelEvent wheel(a, gl->mapToGlobal(a), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(gl, &wheel);
        const bool wheelStep = c.wheelSteps == 1.0f;
        check(stick && !c.stick && c.stickX == 0.0f && wheelStep,
              QStringLiteral("mouse: la cloche segue lo scostamento dal punto premuto (%1, %2) e torna al centro; "
                             "uno scatto di rotella = %3")
                  .arg(double(sx)).arg(double(sy)).arg(double(c.wheelSteps)));
        c.releaseAll();
    }

    // Avanti: W per un secondo, poi un secondo di crociera.
    std::vector<QVector3D> livePos;   // la camera a ogni passo dal vivo, per il volo registrato
    std::vector<QVector3D> liveFront;
    auto flyRecording = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            drive->advance(dt);
            livePos.push_back(camPos());
            liveFront.push_back(camFront());
        }
    };
    c.throttleUp = true;
    flyRecording(60);
    c.throttleUp = false;
    flyRecording(60);
    const QVector3D p1 = camPos();
    const float along = QVector3D::dotProduct(p1 - p0, f0);
    check(along > 0.2f && along < 0.8f && (p1 - p0 - f0 * along).length() < 1e-3f
              && std::abs(gl->sceneTime() - t0 - 2.0f) < 1e-3f && (camFront() - f0).length() < 1e-3f
              && drive->current().speed > 0.25f,
          QStringLiteral("W un secondo: la camera avanza di %1 lungo la vista, senza scarti, alla crociera %2 "
                         "(velocita' %3), T +%4 s")
              .arg(double(along)).arg(double(drive->current().cruise)).arg(double(drive->current().speed))
              .arg(double(gl->sceneTime() - t0)));
    check(m_mw->hasUnsavedWork() || !cleanBefore, QStringLiteral("guidare muove la vista: c'e' lavoro da salvare"));
    // + e -: tutte le velocita' a meta' e di nuovo intere; la crociera le segue.
    {
        const float cruiseBefore = drive->current().cruise;
        sendKey(QEvent::KeyPress, Qt::Key_Minus);
        sendKey(QEvent::KeyRelease, Qt::Key_Minus);
        const float halfScale = c.speedScale;
        flyRecording(1);
        const float halved = drive->current().cruise;
        const bool hudScale = m_mw->m_driveHud->text().contains(QLatin1String("scale 1/2"));
        sendKey(QEvent::KeyPress, Qt::Key_Plus);
        sendKey(QEvent::KeyRelease, Qt::Key_Plus);
        flyRecording(1);
        check(halfScale == 0.5f && c.speedScale == 1.0f && std::abs(halved - cruiseBefore * 0.5f) < 1e-4f
                  && std::abs(drive->current().cruise - cruiseBefore) < 1e-4f && hudScale,
              QStringLiteral("- e +: la scala delle velocita' a meta' (crociera %1 -> %2, indicatore \"scale 1/2\") e "
                             "di nuovo intera (%3)")
                  .arg(double(cruiseBefore)).arg(double(halved)).arg(double(drive->current().cruise)));
    }

    // IL LOOPING: muso in su per piu' di mezzo giro. La camera libera di prima
    // (yaw/pitch, pitch fermo a 89 gradi) non ci arrivava.
    float minFront = 1.0f, minUp = 1.0f;
    c.pitchUp = true;
    for (int i = 0; i < 480; ++i) {
        drive->advance(dt);
        livePos.push_back(camPos());
        liveFront.push_back(camFront());
        minFront = std::min(minFront, QVector3D::dotProduct(camFront(), f0));
        minUp = std::min(minUp, QVector3D::dotProduct(camUp(), u0));
    }
    c.pitchUp = false;
    c.brake = true;
    flyRecording(90);
    c.brake = false;
    check(minFront < -0.9f && minUp < -0.9f && std::abs(drive->current().speed) < 0.05f,
          QStringLiteral("looping: oltre la verticale fino a guardare indietro (%1) a testa in giu' (%2); "
                         "Spazio frena (velocita' %3)")
              .arg(double(minFront)).arg(double(minUp)).arg(double(drive->current().speed)));
    const float tFlight = gl->sceneTime();

    // Spenta: T si ferma, il volo resta.
    m_mw->m_btnDrive->click();
    wait(150);
    {
        const bool off = !m_mw->driveRunning() && m_mw->driveOwnsCamera();
        const bool still = gl->sceneTime() == tFlight;
        const bool nav = ui->btnForward->isEnabled();
        const bool hud = !m_mw->m_driveHud->isVisible();
        const bool slider = m_mw->m_sceneTimeSlider->isEnabled();
        const bool noPath = !m_mw->cameraPath();
        check(off && still && nav && hud && slider && noPath,
              QStringLiteral("DRIVE di nuovo: guida spenta col volo (%1), T fermo a %2 s (%3), tasti del dock accesi (%4), "
                             "indicatore via (%5), cursore T attivo (%6), nessun path (%7)")
                  .arg(off).arg(double(gl->sceneTime())).arg(still).arg(nav).arg(hud).arg(slider).arg(noPath));
    }

    // IL VOLO REGISTRATO. RESET: la camera all'inizio del volo, T = 0.
    m_mw->onResetClicked();
    check(gl->sceneTime() == 0.0f && (camPos() - p0).length() < 1e-4f && (camFront() - f0).length() < 1e-3f,
          QStringLiteral("RESET: T = 0, la camera al punto di partenza del volo (scarto %1)").arg(double((camPos() - p0).length())));
    // Il cursore: le pose del volo dal vivo, ai loro T.
    float seekErr = 0.0f;
    for (int k : { 30, 119, 200, 330, 420 }) {
        if (k >= int(livePos.size())) break;
        m_mw->seekSceneTime(t0 + float(k + 1) * dt);
        seekErr = std::max({ seekErr, (camPos() - livePos[k]).length(), (camFront() - liveFront[k]).length() });
    }
    m_mw->m_sceneTimeSlider->setValue(20);
    const bool sliderAt2 = std::abs(gl->sceneTime() - 2.0f) < 1e-4f && (camPos() - livePos[119]).length() < 1e-3f;
    check(seekErr < 1e-3f && sliderAt2,
          QStringLiteral("cursore T: la camera rifa' il volo (scarto massimo %1); il cursore del dock a 2 s = la "
                         "posa di 2 s").arg(double(seekErr)));
    // Il passo del REC (advanceSceneBy, 1/30 s) da 2 s: il volo, fotogramma per fotogramma.
    m_mw->startDrive();
    float recErr = 0.0f;
    for (int i = 1; i <= 30; ++i) {
        m_mw->advanceSceneBy(1.0f / 30.0f, false);
        const int k = 119 + 2 * i;
        if (k < int(livePos.size())) recErr = std::max(recErr, (camPos() - livePos[k]).length());
    }
    check(recErr < 1e-3f && std::abs(gl->sceneTime() - 3.0f) < 1e-3f && drive->replaying(),
          QStringLiteral("passo del REC a 30 fps da 2 s a 3 s: le pose del volo dal vivo (scarto massimo %1), "
                         "la guida lo sta rifacendo").arg(double(recErr)));
    // Durante il REC il tick dal vivo non fa nulla, coi tasti premuti.
    {
        const float tRec = gl->sceneTime();
        const QVector3D pRec = camPos();
        m_mw->m_isRecording = true;
        c.throttleUp = true;
        wait(200);
        m_mw->m_isRecording = false;
        c.throttleUp = false;
        check(gl->sceneTime() == tRec && (camPos() - pRec).length() < 1e-6f,
              QStringLiteral("REC in corso: il tick dal vivo e' fermo anche con W premuto (T %1 -> %2)")
                  .arg(double(tRec)).arg(double(gl->sceneTime())));
    }
    // Il pilota prende il posto del volo: la traccia si tronca e si riscrive da qui.
    {
        const float endBefore = drive->trackEnd();
        const float tTake = gl->sceneTime();
        c.yawLeft = true;
        fly(30);
        c.yawLeft = false;
        check(endBefore > tTake + 1.0f && std::abs(drive->trackEnd() - gl->sceneTime()) <= CameraDrive::kStep + 1e-4f
                  && !drive->replaying(),
              QStringLiteral("un comando dentro il volo: la traccia (fino a %1 s) si tronca a %2 s e riparte dal pilota "
                             "(fine %3 s)").arg(double(endBefore)).arg(double(tTake)).arg(double(drive->trackEnd())));
    }
    // Dal vivo col timer: T corre col tempo vero.
    {
        const float tLive = gl->sceneTime();
        c.throttleUp = true;
        wait(300);
        c.throttleUp = false;
        const float ran = gl->sceneTime() - tLive;
        check(ran > 0.15f && ran < 0.8f, QStringLiteral("dal vivo: in 0.3 s di attesa T corre di %1 s").arg(double(ran)));
    }
    // Esc spegne.
    sendKey(QEvent::KeyPress, Qt::Key_Escape);
    check(!m_mw->driveRunning() && m_mw->driveOwnsCamera(), QStringLiteral("Esc sulla vista: guida spenta"));
    // Il master (scelta dell'utente, 2026-12-04): la guida non e' un suo
    // modulo, ha il suo tasto. START non la riaccende; STOP la spegne, e un
    // volo fermo non tiene il master su START.
    m_mw->m_btnStart->click();
    const bool masterNotDrive = !m_mw->driveRunning();
    m_mw->performMasterStop();
    m_mw->m_btnDrive->click();
    const bool flying = m_mw->driveRunning() && m_mw->m_btnStart->text().toUpper() == QLatin1String("STOP");
    m_mw->performMasterStop();
    check(masterNotDrive && flying && !m_mw->driveRunning() && m_mw->driveOwnsCamera()
              && m_mw->m_btnStart->text().toUpper() == QLatin1String("START"),
          QStringLiteral("master: START non riaccende la guida (%1); in volo il master e' su STOP (%2), e il suo STOP "
                         "spegne la guida lasciando il volo")
              .arg(masterNotDrive ? 1 : 0).arg(flying ? 1 : 0));

    // --- ESCLUSIVITA' COI MOTI DELLA CAMERA ----------------------------------
    // Le rotazioni dell'ambiente (il giro di tutta la scena): DRIVE le ferma,
    // il GO congeda la guida col suo volo.
    if (!buildDriveScene(kTorus)) return;
    m_mw->selectSceneObject(0);
    check(!m_mw->driveOwnsCamera(), QStringLiteral("una scena nuova: il volo della scena di prima non c'e' piu'"));
    gl->setSpinSpeed(0.6f);
    if (!gl->isObjectRotating(0)) m_mw->onStopClicked();
    const bool spinning = gl->isObjectRotating(0);
    m_mw->m_btnDrive->click();
    const bool goStopped = !gl->isObjectRotating(0) && ui->btnStart_2->text() == QLatin1String("GO");
    c.throttleUp = true;
    fly(20);
    c.throttleUp = false;
    m_mw->onStopClicked();
    check(spinning && goStopped && gl->isObjectRotating(0) && !m_mw->driveRunning() && !m_mw->driveOwnsCamera()
              && !drive->hasTrack() && !gl->m_driveCamera,
          QStringLiteral("ambiente in rotazione: DRIVE ferma il GO; il GO poi congeda la guida e il suo volo"));
    // USCENDO DA DRIVE IL MOTO RIPARTE (segnalazione e scelta dell'utente,
    // 2026-12-04: entrati e usciti da DRIVE, il GO non ripartiva, e il master
    // START andava su STOP riaccendendo la guida ferma). Il tasto e Esc: il GO
    // fermato da DRIVE riparte, il volo si scarta, il master e' su STOP.
    for (const bool esc : { false, true }) {
        m_mw->m_btnDrive->click();
        const bool stopped = !gl->isObjectRotating(0) && m_mw->driveRunning();
        c.throttleUp = true;
        fly(20);
        c.throttleUp = false;
        if (esc) sendKey(QEvent::KeyPress, Qt::Key_Escape);
        else m_mw->m_btnDrive->click();
        check(stopped && gl->isObjectRotating(0) && ui->btnStart_2->text() == QLatin1String("STOP")
                  && !m_mw->driveRunning() && !m_mw->driveOwnsCamera()
                  && m_mw->m_btnStart->text().toUpper() == QLatin1String("STOP"),
              QStringLiteral("%1: il GO fermato da DRIVE riparte (%2), il volo e' scartato (%3), il master e' su %4")
                  .arg(esc ? QStringLiteral("Esc") : QStringLiteral("STOP DRIVE"))
                  .arg(gl->isObjectRotating(0) ? 1 : 0).arg(m_mw->driveOwnsCamera() ? 0 : 1)
                  .arg(m_mw->m_btnStart->text()));
    }
    // Il master STOP in volo ferma tutto e il volo resta; il master START fa
    // ripartire il GO, non la guida.
    {
        m_mw->m_btnDrive->click();
        c.throttleUp = true;
        fly(20);
        c.throttleUp = false;
        m_mw->performMasterStop();
        const bool allStill = !gl->isObjectRotating(0) && !m_mw->driveRunning() && m_mw->driveOwnsCamera()
                              && m_mw->m_btnStart->text().toUpper() == QLatin1String("START");
        m_mw->m_btnStart->click();
        check(allStill && gl->isObjectRotating(0) && !m_mw->driveRunning() && !m_mw->driveOwnsCamera()
                  && m_mw->m_btnStart->text().toUpper() == QLatin1String("STOP"),
              QStringLiteral("master STOP in volo: tutto fermo, il volo resta (%1); master START: riparte il GO (%2), "
                             "non la guida (%3), il master e' su %4")
                  .arg(allStill ? 1 : 0).arg(gl->isObjectRotating(0) ? 1 : 0).arg(m_mw->driveRunning() ? 0 : 1)
                  .arg(m_mw->m_btnStart->text()));
    }
    // Niente in moto prima di DRIVE (il GO fermato a mano): spegnendo non
    // riparte niente e il volo resta; il master START poi avvia il GO, come
    // sempre, e congeda il volo.
    {
        m_mw->onStopClicked();   // GO fermo, la velocita' resta
        const bool goOff = !gl->isObjectRotating(0);
        m_mw->m_btnDrive->click();
        c.throttleUp = true;
        fly(20);
        c.throttleUp = false;
        m_mw->m_btnDrive->click();
        const bool kept = !gl->isObjectRotating(0) && !m_mw->driveRunning() && m_mw->driveOwnsCamera();
        m_mw->m_btnStart->click();
        check(goOff && kept && gl->isObjectRotating(0) && !m_mw->driveRunning() && !m_mw->driveOwnsCamera(),
              QStringLiteral("GO fermo prima di DRIVE: spegnendo non riparte niente e il volo resta (%1); il master "
                             "START avvia il GO (%2), non la guida (%3)")
                  .arg(kept ? 1 : 0).arg(gl->isObjectRotating(0) ? 1 : 0).arg(m_mw->driveRunning() ? 0 : 1));
    }
    m_mw->onStopClicked();
    // Il path: DRIVE lo ferma, il Departure congeda la guida. Quello di
    // Cytherean Coil, scritto sull'ambiente di una scena 4D vuota.
    if (!buildScene(true, {}) || !writeCameraMotionOf(kCoil)) return;
    const bool pathRan = m_mw->pathRunning(CameraPaths::Path4D);
    m_mw->m_btnDrive->click();
    const bool pathStopped = !m_mw->pathRunning(CameraPaths::Path4D) && m_mw->driveRunning()
                             && !m_mw->cameraPath().has_value();
    // 4D: verso W si sposta l'osservatore.
    const float w0 = gl->observerPos().w();
    c.wPlus = true;
    fly(60);
    c.wPlus = false;
    fly(30);
    const float w1 = gl->observerPos().w();
    m_mw->seekSceneTime(gl->sceneTime() - 1.5f + dt);
    const float wBack = gl->observerPos().w();
    check(pathRan && pathStopped && m_mw->driveMovesW() && w1 - w0 > 0.1f && std::abs(wBack - w0) < 0.05f,
          QStringLiteral("Cytherean Coil: DRIVE ferma il path 4D; X porta l'osservatore verso W (%1 -> %2) e il "
                         "cursore lo riporta indietro (%3)").arg(double(w0)).arg(double(w1)).arg(double(wBack)));
    // Un Departure che non parte (equazioni sbagliate) non costa il volo.
    {
        const QString xBefore = ui->lineX_P->text();
        ui->lineX_P->setText(QStringLiteral("sin(t"));
        m_mw->onDepartureClicked();
        const bool kept = m_mw->driveOwnsCamera() && drive->hasTrack() && !m_mw->pathRunning(CameraPaths::Path4D);
        ui->lineX_P->setText(xBefore);
        check(kept, QStringLiteral("Departure con un errore nelle equazioni del path: il path non parte, la guida "
                                   "e il suo volo restano"));
    }
    m_mw->onDepartureClicked();
    check(m_mw->pathRunning(CameraPaths::Path4D) && !m_mw->driveOwnsCamera() && m_mw->cameraPath().has_value(),
          QStringLiteral("Departure: il path riprende la camera, la guida e' congedata"));
    // Il path fermato da DRIVE riparte spegnendola, e il volo si scarta.
    {
        m_mw->m_btnDrive->click();
        const bool pathOff = !m_mw->pathRunning(CameraPaths::Path4D) && m_mw->driveRunning();
        c.throttleUp = true;
        fly(20);
        c.throttleUp = false;
        m_mw->m_btnDrive->click();
        check(pathOff && m_mw->pathRunning(CameraPaths::Path4D) && !m_mw->driveRunning() && !m_mw->driveOwnsCamera()
                  && m_mw->cameraPath().has_value(),
              QStringLiteral("Cytherean Coil: il path 4D fermato da DRIVE riparte spegnendola, il volo e' scartato"));
    }
    m_mw->onDepartureClicked();

    // --- SCENA: l'ambiente si ferma, gli altri oggetti continuano --------------
    if (!buildScene(false, { kSphere })) return;
    const int sphere = gl->selectedObject();
    gl->setSpinSpeed(0.6f);
    if (!gl->isObjectRotating(sphere)) m_mw->onStopClicked();
    m_mw->selectSceneObject(0);
    gl->setSpinSpeed(0.6f);
    if (!gl->isObjectRotating(0)) m_mw->onStopClicked();
    const bool bothSpin = gl->isObjectRotating(0) && gl->isObjectRotating(sphere);
    m_mw->m_btnDrive->click();
    const QQuaternion sphereBefore = gl->objectOrientation(sphere).rotation;
    const float tScene = gl->sceneTime();
    for (int i = 0; i < 6; ++i) m_mw->advanceSceneBy(1.0f / 30.0f, false);
    check(bothSpin && !gl->isObjectRotating(0) && gl->isObjectRotating(sphere) && m_mw->driveRunning()
              && std::abs(QQuaternion::dotProduct(gl->objectOrientation(sphere).rotation, sphereBefore)) < 0.99999f
              && std::abs(gl->sceneTime() - tScene - 0.2f) < 1e-3f,
          QStringLiteral("scena: DRIVE ferma l'ambiente, la sfera continua a girare; il passo del REC avanza T con la "
                         "guida (+%1 s)").arg(double(gl->sceneTime() - tScene)));
    // Con la sfera selezionata STOP DRIVE fa ripartire il GO dell'AMBIENTE
    // (quello che DRIVE aveva fermato), e il volo si scarta.
    m_mw->selectSceneObject(sphere);
    m_mw->m_btnDrive->click();
    check(gl->isObjectRotating(0) && gl->isObjectRotating(sphere) && !m_mw->driveRunning() && !m_mw->driveOwnsCamera(),
          QStringLiteral("scena, sfera selezionata: STOP DRIVE fa ripartire il GO dell'ambiente (%1), la sfera gira "
                         "ancora (%2), il volo e' scartato (%3)")
              .arg(gl->isObjectRotating(0) ? 1 : 0).arg(gl->isObjectRotating(sphere) ? 1 : 0)
              .arg(m_mw->driveOwnsCamera() ? 0 : 1));

    // --- H3: avanti lungo la geodetica di vista, fino al bordo ----------------
    pressNew();
    m_discardOnPrompt = true;
    m_mw->startScene(MainWindow::SceneSpace::SpaceH3);
    wait(300);
    m_discardOnPrompt = false;
    if (!gl->hyperbolicSpace()) {
        check(false, QStringLiteral("H3: la scena non parte"));
        return;
    }
    const H3::Matrix h0 = gl->hyperbolicCamera();
    const double d0 = H3::distance(H3::origin(), h0 * H3::origin());
    m_mw->m_btnDrive->click();
    c.throttleUp = true;
    c.boost = true;
    fly(60);
    const double dMid = H3::distance(H3::origin(), gl->hyperbolicCamera() * H3::origin());
    const float tMid = gl->sceneTime();
    const H3::Matrix hMid = gl->hyperbolicCamera();
    fly(900);
    c.throttleUp = c.boost = false;
    fly(10);
    const double dEnd = H3::distance(H3::origin(), gl->hyperbolicCamera() * H3::origin());
    const double maxD = GLWidget::maxHyperbolicCameraDistance();
    const bool isometry = H3::isometryError(gl->hyperbolicCamera()) < 1e-6;
    const float speedAtWall = drive->current().speed;
    m_mw->seekSceneTime(tMid);
    double midErr = 0.0;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) midErr = std::max(midErr, std::abs(gl->hyperbolicCamera().m[i][j] - hMid.m[i][j]));
    check(std::abs(dMid - d0) > 0.1 && dEnd <= maxD + 1e-6 && dEnd > maxD - 0.5 && isometry && midErr < 1e-4
              && std::abs(speedAtWall) < 1e-3f,
          QStringLiteral("H3: la camera si muove (distanza dal centro %1 -> %2), si ferma al bordo (%3 <= %4) restando "
                         "un'isometria; il cursore rifa' il volo (scarto %5)")
              .arg(d0).arg(dMid).arg(dEnd).arg(maxD).arg(midErr));
    m_mw->stopDrive();

    // --- LA VISTA ESTERNA DI H3: si vola in prospettiva, poi si torna fuori ---
    // Da fuori la palla di Poincare' scivolava nello schermo e non si vedeva
    // dove si volava (scelta dell'utente, 2026-11-28). In volo la proiezione
    // non cambia (2026-12-16): il tasto Projection e' spento, e il clic non fa
    // niente; da fuori e dal semispazio.
    {
        pressNew();
        m_discardOnPrompt = true;
        m_mw->loadSceneFile(m_root + QStringLiteral("/scenes/H3/Moving Torus Ride.json"));
        wait(1500);
        m_discardOnPrompt = false;
        for (int k = 0; k < 3 && gl->projectionMode != GLWidget::Ortho4D; ++k) m_mw->toggleProjection();
        const bool outside = gl->hyperbolicOutsideView();
        m_mw->m_btnDrive->click();
        const bool inside = m_mw->driveRunning() && gl->projectionMode == GLWidget::Perspective4D
                            && !gl->hyperbolicOutsideView();
        const QString buttonInFlight = m_mw->m_btnProjection->text();
        const bool lockedInFlight = !m_mw->m_btnProjection->isEnabled()
                                    && m_mw->m_btnProjection->toolTip().contains(QLatin1String("Stop DRIVE"));
        m_mw->toggleProjection();
        const bool stillPerspective = gl->projectionMode == GLWidget::Perspective4D;
        c.throttleUp = true;
        fly(60);
        c.throttleUp = false;
        m_mw->stopDrive();
        const bool backOutside = gl->hyperbolicOutsideView();
        const bool freeAgain = m_mw->m_btnProjection->isEnabled()
                               && m_mw->m_btnProjection->toolTip().contains(QLatin1String("Poincar"));
        check(outside && inside && backOutside && lockedInFlight && stillPerspective && freeAgain,
              QStringLiteral("vista esterna di H3: DRIVE passa alla prospettiva (tasto \"%1\"), in volo il tasto "
                             "Projection e' spento (%2) e il clic non cambia vista (%3); spento DRIVE torna fuori (%4) e il "
                             "tasto si riaccende col suo tooltip (%5)")
                  .arg(buttonInFlight).arg(lockedInFlight ? 1 : 0).arg(stillPerspective ? 1 : 0).arg(backOutside ? 1 : 0)
                  .arg(freeAgain ? 1 : 0));
        // Dal semispazio lo stesso.
        for (int k = 0; k < 3 && gl->projectionMode != GLWidget::PerspectiveWide4D; ++k) m_mw->toggleProjection();
        const bool halfSpace = gl->hyperbolicHalfSpaceView();
        m_mw->m_btnDrive->click();
        const bool perspective = gl->projectionMode == GLWidget::Perspective4D && !m_mw->m_btnProjection->isEnabled();
        m_mw->stopDrive();
        check(halfSpace && perspective && gl->hyperbolicHalfSpaceView() && m_mw->m_btnProjection->isEnabled(),
              QStringLiteral("dal semispazio di H3: DRIVE passa alla prospettiva col tasto Projection spento (%1), "
                             "spento torna al semispazio (%2)")
                  .arg(perspective ? 1 : 0).arg(gl->hyperbolicHalfSpaceView() ? 1 : 0));
        // Di nuovo la prospettiva, come le prove che seguono si aspettano.
        for (int k = 0; k < 3 && gl->projectionMode != GLWidget::Perspective4D; ++k) m_mw->toggleProjection();
    }

    // --- FUORI DA UNA SCENA IL TASTO E' SPENTO (scelta dell'utente, 2026-12-04) ---
    // Dopo NEW, con una superficie fatta col Run o con un preset: niente
    // scena, niente guida. La accende una scena avviata dal tasto Scene, anche
    // vuota (si vola nello spazio), e una scena aperta da file (la vista
    // esterna di H3, sopra, ne apre una); NEW la rispegne.
    {
        pressNew();
        const bool offAfterNew = !m_mw->m_btnDrive->isEnabled();
        m_mw->m_btnDrive->click();
        m_mw->handleDrivePadButton(GamepadButton::Triangle);
        const bool notStarted = !m_mw->driveRunning() && !m_mw->driveOwnsCamera();
        m_discardOnPrompt = true;
        ui->lineX->setPlainText(QStringLiteral("(1 + 0.3*cos(v))*cos(u)"));
        ui->lineY->setPlainText(QStringLiteral("(1 + 0.3*cos(v))*sin(u)"));
        ui->lineZ->setPlainText(QStringLiteral("0.3*sin(v)"));
        wait(300);
        typeInField(ui->uMinEdit, QStringLiteral("0"));
        typeInField(ui->uMaxEdit, QStringLiteral("2*pi"));
        typeInField(ui->vMinEdit, QStringLiteral("0"));
        typeInField(ui->vMaxEdit, QStringLiteral("2*pi"));
        if (ui->btnRunParametric->isEnabled()) ui->btnRunParametric->click();
        wait(800);
        const bool offAfterRun = !m_mw->isSceneEmpty() && !m_mw->m_btnDrive->isEnabled();
        const bool offWithPreset = loadSurface(kSphere) && !m_mw->m_btnDrive->isEnabled();
        pressNew();
        m_mw->startScene(MainWindow::SceneSpace::Space3D);
        wait(300);
        const bool onInEmptyScene = m_mw->sceneStarted() && m_mw->m_btnDrive->isEnabled();
        pressNew();
        const bool offAgain = !m_mw->m_btnDrive->isEnabled();
        m_discardOnPrompt = false;
        check(offAfterNew && notStarted && offAfterRun && offWithPreset && onInEmptyScene && offAgain,
              QStringLiteral("fuori da una scena: dopo NEW il tasto DRIVE e' spento (%1) e ne' lui ne' il triangolo del "
                             "pad accendono la guida (%2); spento anche con la superficie del Run (%3) e con un preset "
                             "(%4); la scena 3D vuota lo accende (%5), NEW lo rispegne (%6)")
                  .arg(offAfterNew ? 1 : 0).arg(notStarted ? 1 : 0).arg(offAfterRun ? 1 : 0).arg(offWithPreset ? 1 : 0)
                  .arg(onInEmptyScene ? 1 : 0).arg(offAgain ? 1 : 0));
    }

    // --- S3: la camera vola lungo i cerchi massimi ------------------------------
    // La scena S3 avviata dal tasto Scene, vuota, accende il tasto; il
    // triangolo del pad accende la guida. Tutta avanti, senza virate: la camera
    // resta sul cerchio massimo di vista (C0^-1 C e' una traslazione lungo z),
    // passa per l'antipodo del punto di partenza e dopo 2 pi raggi torna
    // dov'era, com'era (la traslazione di 2 pi e' l'identita'); resta
    // un'isometria; il cursore T rifa' il volo.
    {
        pressNew();
        const bool offBefore = !m_mw->m_btnDrive->isEnabled();
        m_discardOnPrompt = true;
        m_mw->startScene(MainWindow::SceneSpace::SpaceS3);
        wait(300);
        m_discardOnPrompt = false;
        const bool s3 = gl->sphericalSpace();
        const bool buttonOn = m_mw->m_btnDrive->isEnabled();
        m_mw->handleDrivePadButton(GamepadButton::Triangle);
        const bool padOn = m_mw->driveRunning() && m_mw->driveOwnsCamera() && gl->m_driveCamera;
        check(offBefore && s3 && buttonOn && padOn,
              QStringLiteral("S3: spento dopo NEW (%1), la scena S3 vuota (%2) accende il tasto DRIVE (%3) e il "
                             "triangolo del pad la guida (%4)")
                  .arg(offBefore ? 1 : 0).arg(s3 ? 1 : 0).arg(buttonOn ? 1 : 0).arg(padOn ? 1 : 0));
        if (s3 && padOn) {
            const S3::Matrix c0 = gl->curvedCamera();
            const S3::Vec4 start = c0 * S3::origin();
            const auto matrixGap = [](const S3::Matrix &a, const S3::Matrix &b) {
                double e = 0.0;
                for (int i = 0; i < 4; ++i)
                    for (int j = 0; j < 4; ++j) e = std::max(e, std::abs(a.m[i][j] - b.m[i][j]));
                return e;
            };
            double offCircle = 0.0, farthest = 0.0, isoErr = 0.0, backGap = 1e9;
            bool passedAntipode = false;
            float tMid = 0.0f;
            S3::Matrix cMid = c0;
            c.throttleUp = c.boost = true;
            for (int i = 0; i < 900; ++i) {
                drive->advance(dt);
                const S3::Matrix &cam = gl->curvedCamera();
                const S3::Matrix rel = S3::inverse(c0) * cam;
                for (int a = 0; a < 4; ++a)
                    for (int b = 0; b < 4; ++b)
                        if (a < 2 || b < 2) offCircle = std::max(offCircle, std::abs(rel.m[a][b] - (a == b ? 1.0 : 0.0)));
                isoErr = std::max(isoErr, S3::isometryError(cam));
                const double d = S3::distance(start, cam * S3::origin());
                farthest = std::max(farthest, d);
                if (d > M_PI - 0.05) passedAntipode = true;
                if (passedAntipode && d < 0.5) backGap = std::min(backGap, matrixGap(cam, c0));
                if (i == 120) {
                    tMid = gl->sceneTime();
                    cMid = cam;
                }
            }
            c.throttleUp = c.boost = false;
            const float tEnd = gl->sceneTime();
            m_mw->seekSceneTime(tMid);
            const double midErr = matrixGap(gl->curvedCamera(), cMid);
            check(offCircle < 1e-5 && isoErr < 1e-6 && passedAntipode && farthest > M_PI - 0.02 && backGap < 0.02
                      && midErr < 1e-4,
                  QStringLiteral("S3: tutta avanti la camera resta sul cerchio massimo di vista (scarto %1), "
                                 "un'isometria (%2); arriva all'antipodo del punto di partenza (distanza massima %3 "
                                 "raggi) e torna dov'era, com'era (scarto %4); il cursore rifa' il volo (scarto %5; "
                                 "T %6)")
                      .arg(offCircle).arg(isoErr).arg(farthest).arg(backGap).arg(midErr).arg(double(tEnd)));
            m_mw->stopDrive();
        }

        // --- IL VOLO COMINCIATO A T > 0 E POI IL RESET (segnalato dall'utente,
        // 2026-12-27: la guida bloccata) --- T torna a zero, prima dell'inizio
        // del volo: a comandi fermi la camera sta nella posa di partenza, ma il
        // primo comando la muove subito. Prima non la muoveva niente finche' T
        // non tornava all'inizio del volo.
        {
            const auto matrixGap = [](const S3::Matrix &a, const S3::Matrix &b) {
                double e = 0.0;
                for (int i = 0; i < 4; ++i)
                    for (int j = 0; j < 4; ++j) e = std::max(e, std::abs(a.m[i][j] - b.m[i][j]));
                return e;
            };
            // Una scena nuova: nessun volo gia' registrato.
            pressNew();
            m_discardOnPrompt = true;
            m_mw->startScene(MainWindow::SceneSpace::SpaceS3);
            wait(300);
            m_discardOnPrompt = false;
            gl->setSceneTime(30.0f);
            m_mw->startDrive();
            const float tStart = gl->sceneTime();
            c.throttleUp = true;
            fly(60);
            c.throttleUp = false;
            m_mw->onResetClicked();
            const float tReset = gl->sceneTime();
            const S3::Matrix atReset = gl->curvedCamera();
            if (!m_mw->driveRunning()) m_mw->startDrive();
            fly(10);
            const double idle = matrixGap(gl->curvedCamera(), atReset);
            c.throttleUp = true;
            fly(60);
            c.throttleUp = false;
            const double moved = matrixGap(gl->curvedCamera(), atReset);
            check(tStart > 29.0f && tReset == 0.0f && idle < 1e-6 && moved > 0.01 && gl->sceneTime() < 2.0f,
                  QStringLiteral("S3: volo cominciato a T = %1, RESET (T = %2) con la guida accesa: a comandi fermi la "
                                 "camera resta alla partenza (scarto %3), tutta avanti si muove subito (scarto %4, T %5)")
                      .arg(double(tStart)).arg(double(tReset)).arg(idle).arg(moved).arg(double(gl->sceneTime())));
            m_mw->stopDrive();
        }

        // --- LE VISTE ESTERNE DI S3: si vola in prospettiva, poi si torna li' ---
        // La stereografica e la carta ortogonale, come la vista esterna di H3.
        // Con un oggetto: sulla scena vuota la proiezione non cambia (non c'e'
        // niente da proiettare).
        m_mw->addShapeToScene(shapePath(kSphere));
        wait(500);
        m_mw->selectSceneObject(0);
        for (const int view : { int(GLWidget::PerspectiveWide4D), int(GLWidget::Ortho4D) }) {
            for (int k = 0; k < 3 && gl->projectionMode != view; ++k) m_mw->toggleProjection();
            const bool outside = gl->projectionMode == view && gl->curvedOutsideView();
            m_mw->m_btnDrive->click();
            const bool inside = m_mw->driveRunning() && gl->projectionMode == GLWidget::Perspective4D
                                && gl->curvedView() == GLWidget::CurvedView::Inside
                                && !m_mw->m_btnProjection->isEnabled();
            m_mw->toggleProjection();   // spento: niente
            c.throttleUp = true;
            fly(30);
            c.throttleUp = false;
            m_mw->stopDrive();
            const bool back = gl->projectionMode == view && m_mw->m_btnProjection->isEnabled();
            check(outside && inside && back,
                  QStringLiteral("vista esterna di S3 (%1, %2): DRIVE passa alla prospettiva col tasto Projection spento "
                                 "(%3), spento torna li' col tasto acceso (%4)")
                      .arg(view == GLWidget::Ortho4D ? QStringLiteral("Orthogonal") : QStringLiteral("Stereographic"))
                      .arg(outside ? 1 : 0).arg(inside ? 1 : 0).arg(back ? 1 : 0));
        }
        for (int k = 0; k < 3 && gl->projectionMode != GLWidget::Perspective4D; ++k) m_mw->toggleProjection();
    }
    pressNew();
    check(!m_mw->driveOwnsCamera() && !gl->m_driveCamera, QStringLiteral("NEW: il volo non c'e' piu'"));
    check(!m_mw->m_btnDrive->isEnabled(), QStringLiteral("NEW dopo S3: il tasto DRIVE e' spento (schermo vuoto)"));

    runDriveFlightFileScenarios();
    runDriveTouchScenarios();
    runDrivePadScenarios();
    runDriveInertiaScenarios();
    runDriveRecordingScenarios();
    runDriveControlsWindowScenarios();
    runDriveCollisionScenarios();
}

// GLI URTI DELLA GUIDA (drivecollision.h). Prima la geometria, sulla CPU, con
// una griglia piana: la sfera della camera si ferma a un raggio dal foglio,
// dalle due parti, ci scivola sopra, si allontana libera, prende gli spigoli,
// non salta il foglio con un passo lungo, segue la posa (posizione e scala).
// Poi la sonda della GPU sulla sfera unitaria: i nodi letti stanno sulla
// sfera; volando contro, la camera si ferma a un raggio e ci scivola; il tasto
// C spegne gli urti (la si attraversa) e li riaccende (da dentro, la parete
// ferma la camera); il cursore T rifa' le pose dell'urto. In una scena conta
// la posa dell'oggetto: una sfera spostata e rimpicciolita.
void ScenarioTest::runDriveCollisionScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Guida libera: urti con le superfici, la camera ci scivola sopra =="));
    const float r = CameraDrive::kCollisionRadius;
    const float tol = 0.002f;
    // UN PAD VERO COLLEGATO (un DualSense in Bluetooth) scrive i suoi assi nei
    // comandi della guida quando l'app e' in primo piano: uno stick che deriva,
    // o toccato, fa virare la camera a meta' di un volo di prova (2026-11-26,
    // fallimenti a caso). Qui un pad finto a riposo.
    Gamepad *realPad = m_mw->m_gamepad;
    if (realPad) {
        GamepadState rest;
        rest.connected = true;
        rest.name = QStringLiteral("Test pad");
        realPad->setTestState(rest);
    }
    auto restorePad = qScopeGuard([realPad] {
        if (realPad) realPad->setTestState(std::nullopt);
    });

    // --- LA GEOMETRIA: il foglio z = 0, da -1 a 1, 10 x 10 celle ---------------
    {
        DriveCollider plane;
        DriveColliderPart part;
        part.nu = part.nv = 10;
        for (int i = 0; i <= 10; ++i) {
            for (int j = 0; j <= 10; ++j) {
                part.points.emplace_back(-1.0f + 0.2f * float(i), -1.0f + 0.2f * float(j), 0.0f);
                part.valid.push_back(1);
            }
        }
        plane.parts.push_back(std::move(part));
        plane.finalize();
        const std::vector<DrivePlacedCollider> world{ { &plane, QMatrix4x4() } };
        bool cHead = false, cOblique = false, cAway = true, cBeside = true, cEdge = false;
        const QVector3D head = driveSlide(world, QVector3D(0.1f, 0.1f, 0.5f), QVector3D(0.0f, 0.0f, -1.0f), r, &cHead);
        const QVector3D oblique = driveSlide(world, QVector3D(0.1f, 0.1f, 0.5f), QVector3D(0.5f, 0.0f, -1.0f), r, &cOblique);
        const QVector3D below = driveSlide(world, QVector3D(0.1f, 0.1f, -0.5f), QVector3D(0.0f, 0.0f, 1.0f), r);
        const QVector3D away = driveSlide(world, QVector3D(0.1f, 0.1f, 0.01f), QVector3D(0.0f, 0.0f, 0.5f), r, &cAway);
        const QVector3D beside = driveSlide(world, QVector3D(1.5f, 0.1f, 0.5f), QVector3D(0.0f, 0.0f, -1.0f), r, &cBeside);
        const QVector3D fast = driveSlide(world, QVector3D(0.1f, 0.1f, 5.0f), QVector3D(0.0f, 0.0f, -10.0f), r);
        // Il centro passa a 0.02 dallo spigolo x = 1: lo tocca e gli gira attorno.
        const QVector3D edge = driveSlide(world, QVector3D(1.02f, 0.1f, 0.5f), QVector3D(0.0f, 0.0f, -1.0f), r, &cEdge);
        const float edgeDist = plane.distance(edge);
        // Il foglio spostato a z = 1 e ingrandito due volte.
        QMatrix4x4 m;
        m.translate(0.0f, 0.0f, 1.0f);
        m.scale(2.0f);
        const std::vector<DrivePlacedCollider> placed{ { &plane, m } };
        const QVector3D scaled = driveSlide(placed, QVector3D(0.2f, 0.2f, 2.0f), QVector3D(0.0f, 0.0f, -2.0f), r);
        const float scaledDist = driveDistance(placed, scaled);
        // IL TAGLIO: la cella x, y in [0, 0.2] senza i suoi due triangoli; la
        // sfera (raggio 0.03) passa dal buco, accanto no.
        plane.parts[0].cut.assign(100, 0);
        plane.parts[0].cut[5 * 10 + 5] = 3;
        bool cHole = true;
        const QVector3D hole = driveSlide(world, QVector3D(0.1f, 0.1f, 0.5f), QVector3D(0.0f, 0.0f, -1.0f), r, &cHole);
        const QVector3D besideHole = driveSlide(world, QVector3D(0.3f, 0.1f, 0.5f), QVector3D(0.0f, 0.0f, -1.0f), r);
        check(!cHole && std::abs(hole.z() + 0.5f) < 1e-5f && std::abs(besideHole.z() - r) < tol,
              QStringLiteral("taglio: dal buco di una cella la camera passa (z %1), accanto si ferma (z %2)")
                  .arg(double(hole.z())).arg(double(besideHole.z())));
        plane.parts[0].cut.clear();
        // LA PARETE CHE SI MUOVE (Moving Torus Ride, 2026-11-26): il foglio sale
        // di 0.01 a passo verso la camera ferma, sopra di lui; poi scende. La
        // camera ne e' spinta e resta a un raggio; scendendo il foglio non la tira.
        QVector3D still(0.1f, 0.1f, 0.05f);
        float worstGap = 1e30f;
        bool pushedUp = false;
        QMatrix4x4 lift;
        for (int i = 1; i <= 30; ++i) {
            lift.setToIdentity();
            lift.translate(0.0f, 0.0f, 0.01f * float(i));
            const std::vector<DrivePlacedCollider> moving{ { &plane, lift } };
            bool pushed = false;
            still = driveSlide(moving, still, QVector3D(), r, &pushed);
            pushedUp = pushedUp || pushed;
            worstGap = std::min(worstGap, still.z() - 0.01f * float(i));
        }
        const float topZ = still.z();
        for (int i = 29; i >= 0; --i) {
            lift.setToIdentity();
            lift.translate(0.0f, 0.0f, 0.01f * float(i));
            still = driveSlide({ { &plane, lift } }, still, QVector3D(), r);
        }
        check(pushedUp && worstGap > r - tol && std::abs(topZ - 0.3f - r) < tol && std::abs(still.z() - topZ) < 1e-6f,
              QStringLiteral("parete in moto: il foglio sale contro la camera ferma e la spinge (sempre a %1 o piu', in "
                             "cima a z %2); scendendo non la tira (z %3)")
                  .arg(double(worstGap)).arg(double(topZ)).arg(double(still.z())));
        // LA PARETE VELOCE (2026-11-28): il foglio sale di 0.1 a passo (6 unita'
        // al secondo: piu' del raggio a passo) verso la camera ferma sopra di
        // lui. Con la posa di prima (driveCarry) la porta con se'; senza, la
        // scavalcava. Un salto di 2 (oltre un'unita' del modello) non la
        // trascina, e allontanandosi il foglio non la tira.
        {
            QVector3D cam(0.1f, 0.1f, 0.05f), old(0.1f, 0.1f, 0.05f);
            float worstFast = 1e30f;
            bool carriedAll = true;
            QMatrix4x4 before, now;
            for (int i = 1; i <= 10; ++i) {
                before.setToIdentity();
                before.translate(0.0f, 0.0f, 0.1f * float(i - 1));
                now.setToIdentity();
                now.translate(0.0f, 0.0f, 0.1f * float(i));
                bool touched = false;
                cam = driveSlide({ { &plane, now, 0.0f, true, before } }, cam, QVector3D(), r, &touched);
                carriedAll = carriedAll && touched;
                worstFast = std::min(worstFast, cam.z() - 0.1f * float(i));
                old = driveSlide({ { &plane, now } }, old, QVector3D(), r);   // senza la posa di prima
            }
            QMatrix4x4 jump, away;
            jump.translate(0.0f, 0.0f, 2.0f);
            away.translate(0.0f, 0.0f, -0.1f);
            const QVector3D afterJump = driveSlide({ { &plane, jump, 0.0f, true, QMatrix4x4() } },
                                                   QVector3D(0.1f, 0.1f, 0.05f), QVector3D(), r);
            const QVector3D afterAway = driveSlide({ { &plane, away, 0.0f, true, QMatrix4x4() } },
                                                   QVector3D(0.1f, 0.1f, 0.05f), QVector3D(), r);
            check(carriedAll && worstFast > r - tol && std::abs(cam.z() - 1.0f - r) < tol && old.z() < 0.1f
                      && std::abs(afterJump.z() - 0.05f) < 1e-6f && std::abs(afterAway.z() - 0.05f) < 1e-6f,
                  QStringLiteral("parete veloce: il foglio sale di 0.1 a passo contro la camera ferma e la porta con se' "
                                 "(sempre a %1 o piu', in cima a z %2; senza la posa di prima la scavalcava, z %3); un "
                                 "salto di 2 non la trascina (z %4), allontanandosi non la tira (z %5)")
                      .arg(double(worstFast)).arg(double(cam.z())).arg(double(old.z())).arg(double(afterJump.z()))
                      .arg(double(afterAway.z())));
        }
        // LO SCHIACCIAMENTO (scena S3 dell'utente, 2026-12-21): il pavimento fermo
        // z = 0 e un coperchio, lo stesso foglio, che scende di 0.005 a passo
        // verso la camera ferma fin quasi al pavimento. Sotto i due raggi di
        // distanza la spinta del coperchio portava il centro oltre il pavimento,
        // e la spinta del pavimento (a due facce) ancora piu' giu': la camera
        // usciva dal tubo, schiacciata da un oggetto in moto contro la parete.
        // Ora nessuna spinta attraversa una superficie: la camera resta sopra il
        // pavimento e il coperchio, per un passo, le passa attraverso.
        {
            QVector3D cam(0.1f, 0.1f, 0.05f);
            float lowest = 1e30f;
            QMatrix4x4 before, now;
            for (int i = 0; i <= 19; ++i) {
                before.setToIdentity();
                before.translate(0.0f, 0.0f, 0.1f - 0.005f * float(i - 1));
                now.setToIdentity();
                now.translate(0.0f, 0.0f, 0.1f - 0.005f * float(i));
                cam = driveSlide({ { &plane, QMatrix4x4() }, { &plane, now, 0.0f, i > 0, before } }, cam, QVector3D(), r);
                lowest = std::min(lowest, cam.z());
            }
            check(lowest > 0.0f,
                  QStringLiteral("schiacciamento: un coperchio scende fin quasi al pavimento con la camera in mezzo, "
                                 "e la camera resta sopra il pavimento (z minima %1, alla fine %2)")
                      .arg(double(lowest)).arg(double(cam.z())));
        }
        check(cHead && std::abs(head.z() - r) < tol && cOblique && std::abs(oblique.x() - 0.6f) < tol
                  && std::abs(oblique.z() - r) < tol && std::abs(below.z() + r) < tol && cAway
                  && std::abs(away.z() - 0.5f - r) < tol && !cBeside && std::abs(beside.z() + 0.5f) < 1e-5f
                  && std::abs(fast.z() - r) < tol && cEdge && edgeDist > r - tol && edge.z() < 0.03f
                  && std::abs(scaled.z() - 1.0f - r) < tol && std::abs(scaledDist - r) < tol,
              QStringLiteral("geometria su un foglio piano: contro si ferma a un raggio (z %1), di sbieco ci scivola "
                             "(x %2, z %3), da sotto anche (z %4), dentro il raggio torna a un raggio e poi "
                             "si allontana (z %5), di "
                             "fianco passa (z %6), un passo di 10 non lo salta (z %7), lo spigolo lo aggira (distanza "
                             "%8, z %9), il foglio spostato e ingrandito (z %10, distanza %11)")
                  .arg(double(head.z())).arg(double(oblique.x())).arg(double(oblique.z())).arg(double(below.z()))
                  .arg(double(away.z())).arg(double(beside.z())).arg(double(fast.z())).arg(double(edgeDist))
                  .arg(double(edge.z())).arg(double(scaled.z())).arg(double(scaledDist)));
    }

    // --- LA GEOMETRIA DEL CAMPO (implicite): la sfera |p|^2 - 1 su una griglia
    // 48^3 di meta' lato 0.8 attorno a (0, 0, 1.2).
    {
        DriveCollider ball;
        DriveFieldGrid &g = ball.field;
        g.center = QVector3D(0.0f, 0.0f, 1.2f);
        g.half = 0.8f;
        g.n = 48;
        g.values.resize(size_t(g.n) * size_t(g.n) * size_t(g.n));
        for (int i = 0; i < g.n; ++i)
            for (int j = 0; j < g.n; ++j)
                for (int k = 0; k < g.n; ++k)
                    g.values[size_t((i * g.n + j) * g.n + k)] = g.node(i, j, k).lengthSquared() - 1.0f;
        ball.finalize();
        const std::vector<DrivePlacedCollider> world{ { &ball, QMatrix4x4() } };
        bool cIn = false, cOut = true;
        const QVector3D in = driveSlide(world, QVector3D(0.05f, 0.0f, 1.9f), QVector3D(0.0f, 0.0f, -1.5f), r, &cIn);
        // Da dentro la parete ferma uguale; fuori dal cubo della griglia non si sa: niente urti.
        const QVector3D inside = driveSlide(world, QVector3D(0.05f, 0.0f, 0.6f), QVector3D(0.0f, 0.0f, 1.0f), r);
        // Attraverso la sfera in z = 0, sotto il cubo (z da 0.4 a 2).
        const QVector3D out = driveSlide(world, QVector3D(0.0f, 3.0f, 0.0f), QVector3D(0.0f, -2.5f, 0.0f), r, &cOut);
        const float dIn = ball.distance(in);
        check(cIn && std::abs(in.length() - 1.0f - r) < tol && std::abs(dIn - r) < tol
                  && std::abs(inside.length() - 1.0f + r) < tol && !cOut,
              QStringLiteral("geometria del campo (sfera su una griglia): da fuori si ferma a %1 dal centro (distanza "
                             "dalla superficie %2), da dentro a %3; fuori dal cubo della griglia nessun urto")
                  .arg(double(in.length())).arg(double(dIn)).arg(double(inside.length())));
        // LO SCIVOLAMENTO SU UNA PARETE CONCAVA (dentro la sfera, segnalato
        // dall'utente il 2026-11-26): premendo di sbieco contro la parete, passo
        // dopo passo, la camera ci scorre sopra. In linea retta lungo una parete
        // concava ci si avvicina a lei a ogni passo: senza riportarla a un raggio,
        // la camera ci entrava a poco a poco e usciva dalla sfera.
        QVector3D slider(0.0f, 0.0f, 0.8f);
        float worstOut = 0.0f;
        for (int i = 0; i < 400; ++i) {
            // Verso +z (contro la parete in alto) e di lato, in un giro: 0.02 a
            // passo (1.2 unita' al secondo). Resta sulla calotta, dentro la griglia.
            const QVector3D dir = QVector3D(std::cos(0.02f * float(i)), std::sin(0.02f * float(i)), 1.5f).normalized();
            slider = driveSlide(world, slider, dir * 0.02f, r);
            worstOut = std::max(worstOut, slider.length());
        }
        check(worstOut > 0.9f && worstOut < 1.0f - r + tol,
              QStringLiteral("scivolando dentro la sfera premuti contro la parete (400 passi) la camera resta dentro: "
                             "al massimo %1 dal centro (parete a %2)")
                  .arg(double(worstOut)).arg(double(1.0f - r)));
    }

    // --- LA SONDA DELLA GPU: la sfera unitaria --------------------------------
    const QString kSphere = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json");
    CameraDrive *drive = m_mw->m_drive;
    DriveControls &c = drive->controls();
    const float dt = 1.0f / 60.0f;
    // PREMUTA CONTRO UNA PARETE si misura dopo kPressSteps passi a contatto.
    // L'urto non toglie la velocita' al veicolo (2026-12-11: la toglieva, e
    // la camera restava incollata invece di scivolare): contro una sfera, appena
    // fuori asse, la camera ci scivola sopra e dopo un po' se ne stacca.
    constexpr int kPressSteps = 10;
    auto camPos = [&]() { return gl->cameraPlacement().column(3).toVector3D(); };
    auto camFront = [&]() { return -gl->cameraPlacement().column(2).toVector3D().normalized(); };
    auto sendKey = [&](QEvent::Type type, int key) {
        QKeyEvent e(type, key, Qt::NoModifier);
        QCoreApplication::sendEvent(gl, &e);
    };
    // La lettura della sonda arriva qualche frame dopo il disegno.
    auto waitProbe = [&](const SurfaceObject &o, int before) {
        for (int k = 0; k < 60; ++k) {
            if (o.driveProbe && o.driveProbe->arrived > before && !o.driveProbe->reading) return true;
            gl->update();
            wait(50);
        }
        return false;
    };
    if (!buildDriveScene(kSphere)) return;
    c.collisions = true;
    const SurfaceObject &sphere = *gl->m_objects[1];
    // A guida spenta la sonda non legge (l'oggetto puo' averne una dalle
    // superfici di prima, con la guida accesa); il suo collider non vale per
    // la sfera: niente urti finche' non rilegge.
    const int arrivedBefore = sphere.driveProbe ? sphere.driveProbe->arrived : 0;
    gl->update();
    wait(200);
    const bool noProbeBefore = (sphere.driveProbe ? sphere.driveProbe->arrived : 0) == arrivedBefore
                               && !(sphere.driveProbe && sphere.driveProbe->reading)
                               && gl->driveSurfaceDistance(QVector3D(0.0f, 0.0f, 1.0f)) > 1e30f;
    m_mw->m_btnDrive->click();
    const bool arrived = waitProbe(sphere, arrivedBefore);
    bool nodes = false;
    float worst = 0.0f;
    if (arrived) {
        const DriveCollider &col = sphere.driveProbe->collider;
        const MeshPart &mp = sphere.engine->getMeshParts().front();
        nodes = col.parts.size() == 1 && col.parts[0].nu == mp.numU && col.parts[0].nv == mp.numV;
        for (size_t k = 0; nodes && k < col.parts[0].points.size(); ++k)
            if (col.parts[0].valid[k]) worst = std::max(worst, std::abs(col.parts[0].points[k].length() - 1.0f));
    }
    check(noProbeBefore && arrived && nodes && worst < 1e-4f,
          QStringLiteral("sonda: a guida spenta non legge, e la superficie di prima non urta; accesa, i nodi della "
                         "griglia disegnata (%1 x %2) arrivano dalla GPU e stanno sulla sfera (scarto %3)")
              .arg(arrived ? sphere.driveProbe->collider.parts.front().nu : 0)
              .arg(arrived ? sphere.driveProbe->collider.parts.front().nv : 0)
              .arg(double(worst)));

    // Contro la sfera, a tutta: la camera si ferma a un raggio dalla superficie.
    const bool aimed = QVector3D::dotProduct(camFront(), -camPos().normalized()) > 0.999f;
    c.throttleUp = true;
    c.boost = true;
    float minR = camPos().length();
    float speedBefore = 0.0f;
    for (int i = 0, pressed = 0; i < 360 && pressed < kPressSteps; ++i) {
        if (pressed == 0) speedBefore = drive->m_track.back().speed;
        drive->advance(dt);
        minR = std::min(minR, camPos().length());
        if (drive->contact()) ++pressed;
    }
    const float stopR = camPos().length();
    const bool touching = drive->contact();
    const float pressedSpeed = drive->m_track.back().speed;
    const float tStop = gl->sceneTime();
    const QVector3D pStop = camPos();
    check(aimed && minR > 1.0f + r - tol && stopR < 1.0f + r + 0.005f && touching && speedBefore > 0.5f
              && pressedSpeed >= speedBefore,
          QStringLiteral("contro la sfera a tutta (W e Maiuscole): la camera si ferma a %1 dal centro (raggio della "
                         "camera %2, minimo %3), a contatto, e il veicolo tiene la sua velocita' (%4 prima "
                         "dell'urto, %5 dopo %6 passi a contatto)")
              .arg(double(stopR)).arg(double(r)).arg(double(minR)).arg(double(speedBefore))
              .arg(double(pressedSpeed)).arg(kPressSteps));

    // Virando tenendo W: scivola sulla sfera senza entrarci, finche' se ne
    // stacca. A ogni passo a contatto il moto e' quello del veicolo senza la
    // parte contro la superficie: velocita' per il seno dell'angolo fra la
    // direzione di volo e la normale (la velocita' cresce ancora: basta
    // quella di prima dell'urto). Si confronta da 20 gradi in su, dove il
    // passo vale qualcosa; quando l'urto azzerava la velocita' a ogni passo,
    // la camera ne faceva una piccola parte (incollata alla parete).
    c.yawLeft = true;
    int slidSteps = 0;
    double slidWay = 0.0, expectedWay = 0.0;
    for (int i = 0; i < 120 && camPos().length() < 1.0f + r + 0.05f; ++i) {
        const QVector3D before = camPos();
        const float sinOff = QVector3D::crossProduct(camFront(), before.normalized()).length();
        drive->advance(dt);
        minR = std::min(minR, camPos().length());
        const float stepWay = (camPos() - before).length();
        if (drive->contact() && stepWay > 1e-4f) ++slidSteps;
        if (drive->contact() && sinOff > 0.34f) {
            slidWay += stepWay;
            expectedWay += double(speedBefore * dt * sinOff);
        }
    }
    c.yawLeft = false;
    const float slid = (camPos() - pStop).length();
    const double slideRatio = expectedWay > 0.0 ? slidWay / expectedWay : 0.0;
    check(slidSteps > 20 && slid > 0.05f && minR > 1.0f + r - tol && expectedWay > 0.05 && slideRatio > 0.7,
          QStringLiteral("virando con W tenuto la camera scivola sulla sfera: %1 passi a contatto in moto, %2 di "
                         "strada, mai dentro (minimo %3); da 20 gradi dalla normale scorre a %4 della velocita' "
                         "lungo la parete (%5 su %6)")
              .arg(slidSteps).arg(double(slid)).arg(double(minR)).arg(slideRatio, 0, 'f', 2)
              .arg(slidWay, 0, 'f', 3).arg(expectedWay, 0, 'f', 3));

    // C spegne gli urti: la sfera si attraversa. Riaccesi da dentro, la parete
    // ferma la camera dall'altra parte del foglio.
    c.yawLeft = false;
    c.boost = false;
    c.throttleUp = false;
    c.brake = true;
    for (int i = 0; i < 60; ++i) drive->advance(dt);
    c.brake = false;
    // Di nuovo dove si era fermata, verso il centro: scivolando se n'e'
    // staccata, e frenando si e' allontanata.
    {
        QMatrix4x4 m;
        m.translate(pStop);
        m.rotate(QQuaternion::fromDirection(pStop.normalized(), QVector3D(0.0f, 1.0f, 0.0f)));
        gl->setEuclideanCameraPlacement(m);
    }
    sendKey(QEvent::KeyPress, Qt::Key_C);
    sendKey(QEvent::KeyRelease, Qt::Key_C);
    const bool off = !c.collisions;
    c.throttleUp = true;
    float insideR = camPos().length();
    for (int i = 0; i < 120; ++i) {
        drive->advance(dt);
        insideR = std::min(insideR, camPos().length());
    }
    const bool hudOff = m_mw->m_driveHud && m_mw->m_driveHud->text().contains(QLatin1String("collisions off"));
    sendKey(QEvent::KeyPress, Qt::Key_C);
    sendKey(QEvent::KeyRelease, Qt::Key_C);
    const bool on = c.collisions;
    float maxInside = 0.0f;
    for (int i = 0; i < 240; ++i) {
        drive->advance(dt);
        maxInside = std::max(maxInside, camPos().length());
    }
    c.throttleUp = false;
    const bool hudOn = !m_mw->m_driveHud->text().contains(QLatin1String("collisions off"));
    check(off && hudOff && insideR < 0.9f && on && hudOn && maxInside < 1.0f - r + tol,
          QStringLiteral("C: urti spenti (indicatore \"collisions off\"), la camera entra nella sfera (%1 dal "
                         "centro); riaccesi, da dentro la parete la ferma (al massimo %2)")
              .arg(double(insideR)).arg(double(maxInside)));

    // Il volo registrato rifa' le pose dell'urto.
    m_mw->seekSceneTime(tStop);
    const float replayErr = (camPos() - pStop).length();
    check(replayErr < 1e-3f, QStringLiteral("il cursore T rifa' l'urto: al T del contatto la camera e' dove si era "
                                            "fermata (scarto %1)").arg(double(replayErr)));
    m_mw->stopDrive();

    // --- SENZA COMPUTE SHADER (GLES 3.0 su qualche Android) -------------------
    // La sonda non legge e la camera attraversa la sfera, con gli urti accesi:
    // l'indicatore lo dice, e la legenda non offre il tasto C.
    if (buildDriveScene(kSphere)) {
        gl->m_driveNoCompute = true;
        auto restoreCompute = qScopeGuard([gl] { gl->m_driveNoCompute = false; });
        c.collisions = true;
        const SurfaceObject &bare = *gl->m_objects[1];
        const int before = bare.driveProbe ? bare.driveProbe->arrived : 0;
        m_mw->m_btnDrive->click();
        const bool probed = waitProbe(bare, before);
        const bool aimedBare = QVector3D::dotProduct(camFront(), -camPos().normalized()) > 0.999f;
        c.throttleUp = true;
        c.boost = true;
        float throughR = camPos().length();
        for (int i = 0; i < 360; ++i) {
            drive->advance(dt);
            throughR = std::min(throughR, camPos().length());
        }
        c.throttleUp = false;
        c.boost = false;
        const QString hud = m_mw->m_driveHud ? m_mw->m_driveHud->text() : QString();
        check(!probed && aimedBare && throughR < 0.9f && c.collisions && !drive->contact()
                  && hud.contains(QLatin1String("collisions unavailable on this device"))
                  && !hud.contains(QLatin1String("collisions off")) && !hud.contains(QLatin1String("C collisions")),
              QStringLiteral("senza compute shader: la sonda non legge, la camera attraversa la sfera con gli urti "
                             "accesi (fino a %1 dal centro); l'indicatore dice \"collisions unavailable on this "
                             "device\" e la legenda non offre C")
                  .arg(double(throughR)));
        m_mw->stopDrive();
    }

    // --- UN OGGETTO VELOCE (2026-11-28): la sfera corre contro la camera ferma
    // a 0.15 per passo (9 unita' al secondo, piu' di due raggi della camera a
    // passo), un disegno per passo come dal vivo. La camera e' portata via
    // (driveCarry), mai dentro; prima la sfera la scavalcava. Si misura la
    // camera della fisica, l'ultimo passo della traccia: quella mostrata e'
    // interpolata fra gli ultimi due passi e resta indietro di una frazione.
    if (buildDriveScene(kSphere)) {
        c.collisions = true;
        const SurfaceObject &fast = *gl->m_objects[1];
        m_mw->m_btnDrive->click();
        // La lettura della sfera di prima puo' valere ancora (stesso vertex): basta che sia usabile.
        for (int k = 0; k < 60 && !gl->driveColliderUsable(fast); ++k) {
            gl->update();
            wait(50);
        }
        const bool arrivedFast = gl->driveColliderUsable(fast);
        // setObjectPosition muove il selezionato, e la guida seleziona
        // l'ambiente: la sfera, con la funzione interna (non quella dell'elenco).
        m_mw->selectSceneObject(1);
        const QSignalBlocker noDriveTick(drive->m_timer);
        const QVector3D cam0 = camPos();
        const QVector3D start = fast.position;
        const QVector3D toward = (cam0 - start).normalized();
        const int steps = int(std::ceil(((cam0 - start).length() + 1.0f) / 0.15f));   // oltre la camera
        float worst = 1e30f;
        bool followed = true;
        for (int i = 1; i <= steps; ++i) {
            const QVector3D at = start + toward * (0.15f * float(i));
            gl->setObjectPosition(at);
            for (int k = 0; k < 30 && (fast.model.column(3).toVector3D() - at).length() > 1e-4f; ++k) {
                gl->update();
                wait(10);
            }
            followed = followed && (fast.model.column(3).toVector3D() - at).length() <= 1e-4f;
            drive->advance(dt);
            worst = std::min(worst, (drive->m_track.back().pos - fast.model.column(3).toVector3D()).length());
        }
        const float pushedBy = (drive->m_track.back().pos - cam0).length();
        gl->setObjectPosition(start);
        check(arrivedFast && followed && worst > 1.0f + r - tol && pushedBy > 1.0f,
              QStringLiteral("oggetto veloce: la sfera corre contro la camera ferma a 0.15 per passo (%1 passi) e la "
                             "porta via di %2, mai dentro (distanza minima dal centro %3, raggio 1 + %4; sonda %5, "
                             "sfera al suo posto a ogni passo %6)")
                  .arg(steps).arg(double(pushedBy)).arg(double(worst)).arg(double(r)).arg(arrivedFast ? 1 : 0)
                  .arg(followed ? 1 : 0));
        m_mw->stopDrive();
    }

    // --- 4D: verso W la proiezione cambia, e la sonda la rilegge -------------
    // Clifford's Torus e' uno script: la sonda nasce anche dal suo vertex.
    if (buildDriveScene(QStringLiteral("surfaces/Parametric/Surfaces/Equations/S3/Clifford's Torus.json"))) {
        const SurfaceObject &torus = *gl->m_objects[1];
        const int before4D = torus.driveProbe ? torus.driveProbe->arrived : 0;
        m_mw->m_btnDrive->click();
        const bool first = waitProbe(torus, before4D);
        const int afterFirst = first ? torus.driveProbe->arrived : 0;
        const size_t k = first ? torus.driveProbe->collider.parts.front().points.size() / 3 : 0;
        const QVector3D node = first ? torus.driveProbe->collider.parts.front().points[k] : QVector3D();
        const bool movesW = m_mw->driveMovesW();
        c.wPlus = true;
        for (int i = 0; i < 60; ++i) drive->advance(dt);
        c.wPlus = false;
        for (int i = 0; i < 30; ++i) drive->advance(dt);
        const bool again = waitProbe(torus, afterFirst);
        const float moved = again ? (torus.driveProbe->collider.parts.front().points[k] - node).length() : 0.0f;
        check(first && movesW && again && moved > 1e-3f,
              QStringLiteral("4D (Clifford's Torus, uno script): la sonda legge la proiezione; verso W (X) la "
                             "proiezione cambia e la sonda la rilegge (un nodo si sposta di %1)")
                  .arg(double(moved)));
        m_mw->stopDrive();
    }

    // LA CAMERA CONTRO UN PUNTO della superficie (mondo), lungo `dir`: parte a
    // 0.8 da lui, tutta avanti (al massimo 4 s) fino a kPressSteps passi a
    // contatto. La distanza dalla superficie piu' vicina non scende mai sotto
    // il raggio, e alla fine la tocca.
    struct Approach {
        bool aimed = false, contact = false;
        float minDist = 1e30f, endDist = 1e30f;
    };
    auto approach = [&](const QVector3D &target, const QVector3D &dir) {
        Approach a;
        const QVector3D d = dir.normalized();
        const QVector3D up = std::abs(d.y()) < 0.9f ? QVector3D(0.0f, 1.0f, 0.0f) : QVector3D(1.0f, 0.0f, 0.0f);
        c.releaseAll();
        c.brake = true;
        for (int i = 0; i < 60; ++i) drive->advance(dt);
        c.brake = false;
        QMatrix4x4 m;
        m.translate(target - d * 0.8f);
        m.rotate(QQuaternion::fromDirection(-d, up));
        gl->setEuclideanCameraPlacement(m);
        a.aimed = QVector3D::dotProduct(camFront(), d) > 0.999f;
        c.throttleUp = c.boost = true;
        for (int i = 0, pressed = 0; i < 240 && pressed < kPressSteps; ++i) {
            drive->advance(dt);
            a.minDist = std::min(a.minDist, gl->driveSurfaceDistance(camPos()));
            if (drive->contact()) ++pressed;
        }
        c.throttleUp = c.boost = false;
        a.endDist = gl->driveSurfaceDistance(camPos());
        a.contact = drive->contact();
        return a;
    };
    auto approachText = [](const Approach &a) {
        return QStringLiteral("distanza minima %1, alla fine %2, a contatto %3")
            .arg(double(a.minDist)).arg(double(a.endDist)).arg(a.contact ? 1 : 0);
    };
    auto approachOk = [&](const Approach &a) {
        return a.aimed && a.contact && a.minDist > r - tol && a.endDist < r + 0.01f;
    };

    // --- I TUBI ATTORNO A UNA CURVA (Solid Curves): il tubo intero, anelli del
    // raggio del tubo di ogni parte; con piu' tubi, ciascuno col suo blocco.
    for (const QString &rel : { QStringLiteral("surfaces/Parametric/Solid Curves/Single Curves/Trefoil Knot.json"),
                                QStringLiteral("surfaces/Parametric/Solid Curves/Multi Curves/Borromean Rings.json") }) {
        if (!buildDriveScene(rel)) continue;
        const SurfaceObject &tube = *gl->m_objects[1];
        const int before = tube.driveProbe ? tube.driveProbe->arrived : 0;
        m_mw->m_btnDrive->click();
        const bool arrivedTube = waitProbe(tube, before);
        bool rings = false;
        float ringErr = 1e30f;
        QStringList radii;
        Approach a;
        const std::vector<MeshPart> &mps = tube.engine->getMeshParts();
        if (arrivedTube && tube.driveProbe->kind == DriveProbe::Tube
            && tube.driveProbe->collider.parts.size() == mps.size()) {
            ringErr = 0.0f;
            rings = true;
            for (size_t k = 0; k < mps.size(); ++k) {
                const DriveColliderPart &part = tube.driveProbe->collider.parts[k];
                const float radius = tube.tubeRadius * (mps[k].tubeThickness >= 0.0f ? mps[k].tubeThickness : 1.0f);
                radii << QString::number(double(radius));
                const auto ringCenter = [&](int i) {
                    QVector3D s;
                    for (int j = 0; j < part.nv; ++j) s += part.points[size_t(i * (part.nv + 1) + j)];
                    return s / float(part.nv);
                };
                float err = 0.0f;
                for (int i = 0; i <= part.nu; i += std::max(1, part.nu / 16)) {
                    const QVector3D centre = ringCenter(i);
                    for (int j = 0; j <= part.nv; ++j)
                        err = std::max(err, std::abs((part.points[size_t(i * (part.nv + 1) + j)] - centre).length() - radius));
                }
                ringErr = std::max(ringErr, err / radius);
                rings = rings && part.nv > 2;
                if (k == 0) {
                    // Dal di fuori, lungo la normale di un anello.
                    const int i = part.nu / 3;
                    const QVector3D node = tube.model.map(part.points[size_t(i * (part.nv + 1))]);
                    a = approach(node, tube.model.map(ringCenter(i)) - node);
                }
            }
            rings = rings && ringErr < 0.02f;
        }
        check(arrivedTube && rings && approachOk(a),
              QStringLiteral("tubo (%1, %2 parti): la sonda legge il tubo, anelli di raggio %3 attorno alla curva "
                             "(scarto relativo %4); contro il tubo la camera si ferma sulla parete (%5)")
                  .arg(QFileInfo(rel).baseName()).arg(mps.size()).arg(radii.join(QStringLiteral(", ")))
                  .arg(double(ringErr)).arg(approachText(a)));
        m_mw->stopDrive();
    }

    // --- IL TAGLIO SULLA GPU: Hopf Tori con A = 2 taglia le mesh oltre la seconda
    if (buildDriveScene(QStringLiteral("surfaces/Parametric/Surfaces/Multi Meshes/S3/Hopf Tori.json"))) {
        m_mw->ui->aSlider->setValue(200);
        wait(300);
        const SurfaceObject &hopf = *gl->m_objects[1];
        const int before = hopf.driveProbe ? hopf.driveProbe->arrived : 0;
        m_mw->m_btnDrive->click();
        const bool arrivedHopf = waitProbe(hopf, before);
        int whole = 0, none = 0, mixed = 0;
        QStringList parts;
        bool expected = arrivedHopf && hopf.driveProbe->cutCompiled;
        if (arrivedHopf) {
            const DriveCollider &col = hopf.driveProbe->collider;
            const std::vector<MeshPart> &mps = hopf.engine->getMeshParts();
            for (size_t k = 0; k < col.parts.size() && k < mps.size(); ++k) {
                const std::vector<unsigned char> &cut = col.parts[k].cut;
                const size_t n = size_t(std::count(cut.begin(), cut.end(), (unsigned char)3));
                const bool all = !cut.empty() && n == cut.size();
                const bool zero = !cut.empty() && std::count(cut.begin(), cut.end(), (unsigned char)0) == qsizetype(cut.size());
                all ? ++whole : zero ? ++none : ++mixed;
                parts << QStringLiteral("%1:%2").arg(mps[k].meshIndex).arg(all ? "tagliata" : zero ? "intera" : "a pezzi");
                expected = expected && (mps[k].meshIndex >= 2 ? all : zero);
            }
        }
        check(expected && whole > 0 && none == 2 && mixed == 0,
              QStringLiteral("taglio (Hopf Tori, A = 2): la sonda valuta cutHere e i triangoli delle mesh tagliate non "
                             "urtano (%1)").arg(parts.join(QStringLiteral(", "))));
        m_mw->stopDrive();
    }

    // --- UN FLUSSO GEODETICO: la mesh custom coi suoi triangoli ---------------
    if (buildDriveScene(QStringLiteral("surfaces/Parametric/Surfaces/Geodesic Flows/R3/Tangent Developable of a Helix.json"))) {
        const SurfaceObject &flow = *gl->m_objects[1];
        const int before = flow.driveProbe ? flow.driveProbe->arrived : 0;
        m_mw->m_btnDrive->click();
        const bool arrivedFlow = waitProbe(flow, before);
        bool same = false;
        float nodeErr = 1e30f;
        size_t triangles = 0;
        Approach a;
        if (arrivedFlow && flow.driveProbe->kind == DriveProbe::Custom && flow.driveProbe->collider.parts.size() == 1) {
            const DriveColliderPart &part = flow.driveProbe->collider.parts.front();
            const std::vector<Vertex> &verts = flow.engine->getVertices();
            const std::vector<unsigned int> &idx = flow.engine->getIndices();
            triangles = part.indices.size() / 3;
            // In R3 (w = 0, nessuna rotazione 4D) la proiezione lascia i punti dove sono.
            float maxW = 0.0f;
            nodeErr = 0.0f;
            for (size_t k = 0; k < verts.size() && k < part.points.size(); ++k) {
                maxW = std::max(maxW, std::abs(verts[k].position.w()));
                nodeErr = std::max(nodeErr, (part.points[k] - verts[k].position.toVector3D()).length());
            }
            same = part.points.size() == verts.size() && part.indices == idx && maxW < 1e-6f && nodeErr < 1e-4f;
            // Contro il triangolo di mezzo, lungo la sua normale.
            const size_t t = triangles / 2;
            const QVector3D p0 = flow.model.map(part.points[part.indices[3 * t]]);
            const QVector3D p1 = flow.model.map(part.points[part.indices[3 * t + 1]]);
            const QVector3D p2 = flow.model.map(part.points[part.indices[3 * t + 2]]);
            const QVector3D n = QVector3D::crossProduct(p1 - p0, p2 - p0).normalized();
            a = approach((p0 + p1 + p2) / 3.0f, -n);
        }
        check(arrivedFlow && same && approachOk(a),
              QStringLiteral("flusso geodetico (Tangent Developable of a Helix): la sonda legge i vertici della mesh "
                             "custom (scarto %1) coi suoi %2 triangoli; contro la mesh la camera si ferma (%3)")
                  .arg(double(nodeErr)).arg(triangles).arg(approachText(a)));
        m_mw->stopDrive();
    }

    // --- LE IMPLICITE (ray marching): la sfera x^2 + y^2 + z^2 = 1 -----------
    // Il cubo della griglia segue la camera a ogni disegno: qui un frame per passo, come dal vivo.
    auto flyRendered = [&](int steps, const std::function<void()> &each) {
        for (int i = 0; i < steps; ++i) {
            drive->advance(dt);
            each();
            gl->update();
            wait(17);
        }
    };
    // Lo stesso contro una parete: si ferma dopo kPressSteps passi a contatto.
    auto pressRendered = [&](int steps, const std::function<void()> &each) {
        for (int i = 0, pressed = 0; i < steps && pressed < kPressSteps; ++i) {
            drive->advance(dt);
            each();
            gl->update();
            wait(17);
            if (drive->contact()) ++pressed;
        }
    };
    if (buildDriveScene(QStringLiteral("surfaces/Implicit/3D/Sphere.json"))) {
        const SurfaceObject &ball = *gl->m_objects[1];
        const int before = ball.driveProbe ? ball.driveProbe->arrived : 0;
        gl->update();
        wait(100);
        const float nearOff = gl->m_uboData.u_rayNear;
        m_mw->m_btnDrive->click();
        const bool arrivedBall = waitProbe(ball, before);
        // Il marcher comincia dal near della guida: la parete si disegna fino a
        // dove la camera si ferma (scelta dell'utente, 2026-11-28; era 0.3).
        const float nearOn = gl->m_uboData.u_rayNear;
        check(nearOff == GLWidget::kRayMarchNear && nearOn == CameraDrive::kMarcherNear,
              QStringLiteral("il ray marcher comincia a %1 dalla camera fuori dalla guida, a %2 con la guida")
                  .arg(double(nearOff)).arg(double(nearOn)));
        // Il campo letto e' quello dell'equazione: |p|^2 - 1 nei nodi.
        float fieldErr = 1e30f;
        if (arrivedBall && ball.driveProbe->kind == DriveProbe::Implicit && !ball.driveProbe->collider.field.empty()) {
            const DriveFieldGrid &g = ball.driveProbe->collider.field;
            fieldErr = 0.0f;
            for (int i = 0; i < g.n; i += 7)
                for (int j = 0; j < g.n; j += 7)
                    for (int k = 0; k < g.n; k += 7) {
                        const QVector3D p = g.node(i, j, k);
                        fieldErr = std::max(fieldErr, std::abs(g.values[size_t((i * g.n + j) * g.n + k)] - (p.lengthSquared() - 1.0f)));
                    }
        }
        // Contro la sfera, a tutta, con un disegno per passo.
        const bool aimed = QVector3D::dotProduct(camFront(), -camPos().normalized()) > 0.999f;
        const float startR = camPos().length();
        float minR = startR;
        int probes = ball.driveProbe ? ball.driveProbe->arrived : 0;
        c.throttleUp = c.boost = true;
        pressRendered(300, [&] { minR = std::min(minR, camPos().length()); });
        c.throttleUp = c.boost = false;
        probes = (ball.driveProbe ? ball.driveProbe->arrived : 0) - probes;
        const float stopR = camPos().length();
        const bool touching = drive->contact();
        // Davanti a un'implicita la camera si ferma dove il marcher la disegna ancora.
        const float rImplicit = CameraDrive::kMarcherNear + r;
        check(arrivedBall && fieldErr < 1e-3f && aimed && minR > 1.0f + rImplicit - tol
                  && stopR < 1.0f + rImplicit + 0.005f && touching,
              QStringLiteral("implicita (Sphere): la sonda legge il campo attorno alla camera (scarto dall'equazione "
                             "%1); da %2 contro la sfera la camera si ferma a %3 dal centro (minimo %4: il marcher "
                             "disegna da %5 in la', piu' il raggio della camera), a contatto; il cubo della griglia "
                             "l'ha seguita (%6 letture)")
                  .arg(double(fieldErr)).arg(double(startR)).arg(double(stopR)).arg(double(minR))
                  .arg(double(CameraDrive::kMarcherNear)).arg(probes));
        // IL CAMPO COSTANTE (il vuoto "1.0" dell'ambiente di NEW in Ray
        // Marching): con la guida accesa la sonda non lo legge piu' (2026-11-28;
        // prima si rileggeva a ogni passo degli orologi). La sfera non usa ne'
        // il tempo ne' la texture.
        const bool sphereStatic = !ball.driveProbe->fieldEmpty && !ball.driveProbe->fieldUsesTime
                                  && !ball.driveProbe->fieldUsesTexture;
        m_mw->selectSceneObject(1);   // l'equazione e' del selezionato; la guida ha scelto l'ambiente
        gl->setImplicitEquation(QStringLiteral("1.0"));
        gl->validateAndApplyImplicitShader(QStringLiteral("1.0"), QString(), QString());
        gl->rebuildShader();
        const int readsBefore = ball.driveProbe->arrived;
        for (int k = 0; k < 20; ++k) {
            gl->update();
            wait(30);
        }
        const bool emptySkipped = ball.driveProbe->implicitGen == ball.implicitPipelineGen && ball.driveProbe->fieldEmpty
                                  && ball.driveProbe->arrived == readsBefore && !gl->driveColliderUsable(ball);
        check(sphereStatic && emptySkipped,
              QStringLiteral("cosa legge il campo: la sfera ne' tempo ne' texture (%1); il campo costante \"1.0\" non si "
                             "legge piu' (%2, letture %3 -> %4)")
                  .arg(sphereStatic ? 1 : 0).arg(emptySkipped ? 1 : 0).arg(readsBefore).arg(ball.driveProbe->arrived));
        m_mw->stopDrive();
    }

    // --- LA SFERA DI DEFAULT DEL RAY MARCHING (a guscio), DA DENTRO ----------
    // Il caso segnalato dall'utente (2026-11-26): dentro la sfera con lo zoom
    // del mouse, poi DRIVE e avanti contro la parete: usciva.
    // In una scena 3D, con la sfera del ray marching (la stessa equazione di
    // quella di default).
    if (buildDriveScene(QStringLiteral("surfaces/Implicit/3D/Sphere.json"))) {
        const SurfaceObject &ball = *gl->m_objects[1];
        const bool shell = ball.engineMode == SurfaceObject::ModeImplicit && ball.eqImplicitF.contains(QLatin1String("x^2"));
        m_mw->selectSceneObject(0);   // lo zoom muove la camera con l'ambiente selezionato
        wait(100);
        const float outside = gl->cameraPlacement().column(3).toVector3D().length();
        gl->zoomCamera(outside - 0.4f);   // la camera a 0.4 dal centro, che guarda il centro
        wait(200);
        const float insideStart = camPos().length();
        const int before = ball.driveProbe ? ball.driveProbe->arrived : 0;
        m_mw->m_btnDrive->click();
        const bool arrivedBall = waitProbe(ball, before);
        const float rImplicit = CameraDrive::kMarcherNear + r;
        float maxR = camPos().length();
        c.throttleUp = true;
        flyRendered(300, [&] { maxR = std::max(maxR, camPos().length()); });
        c.throttleUp = false;
        const float endR = camPos().length();
        // CIO' CHE SI VEDE: davanti, la parete. Il marcher non disegna piu' vicino
        // di kMarcherNear: fermata piu' vicina, al centro della vista c'era lo
        // sfondo, la camera "fuori" dalla sfera.
        gl->update();
        wait(100);
        const QImage frame = gl->grabFramebuffer();
        frame.save(m_outDir + QStringLiteral("/drive_implicit_wall.png"));   // la parete vista da vicino
        const QColor centre = frame.pixelColor(frame.width() / 2, frame.height() / 2);
        const QColor bg = QColor::fromRgbF(gl->m_bgColor.x(), gl->m_bgColor.y(), gl->m_bgColor.z());
        const int seen = std::abs(centre.red() - bg.red()) + std::abs(centre.green() - bg.green())
                         + std::abs(centre.blue() - bg.blue());
        check(shell && arrivedBall && insideStart < 0.5f && maxR < 1.0f - rImplicit + tol
                  && endR > 1.0f - rImplicit - 0.01f && seen > 30,
              QStringLiteral("sfera di default del ray marching, da dentro (camera a %1 dal centro): DRIVE e avanti, "
                             "la parete la ferma dove il marcher la disegna ancora (al massimo %2, alla fine %3) e al "
                             "centro della vista c'e' la parete, non lo sfondo (scarto dallo sfondo %4)")
                  .arg(double(insideStart)).arg(double(maxR)).arg(double(endR)).arg(seen));
        // Contro la parete, virando con W tenuto: a velocita' normale, poi con le
        // Maiuscole, poi beccheggiando. La camera scivola sulla parete, dentro.
        float slideMax = 0.0f;
        int slid = 0;
        const QVector3D wallStart = camPos();
        for (int phase = 0; phase < 3; ++phase) {
            c.throttleUp = true;
            c.yawLeft = phase < 2;
            c.boost = phase == 1;
            c.pitchUp = phase == 2;
            flyRendered(180, [&] {
                slideMax = std::max(slideMax, camPos().length());
                if (drive->contact()) ++slid;
            });
        }
        c.releaseAll();
        const float slideWay = (camPos() - wallStart).length();
        check(slideMax < 1.0f - rImplicit + tol && slid > 30 && slideWay > 0.1f,
              QStringLiteral("dentro la sfera di default, virando con W tenuto (anche con le Maiuscole e beccheggiando, "
                             "9 s): la camera scivola sulla parete (%1 passi a contatto, %2 di strada) senza uscire (al "
                             "massimo %3 dal centro)")
                  .arg(slid).arg(double(slideWay)).arg(double(slideMax)));
        m_mw->stopDrive();
        m_mw->ui->tabModeSelector->setCurrentIndex(0);
        wait(800);
    }

    // --- LA SUPERFICIE INTERNA (direttiva Inner:): Ergosphere ------------------
    // Fuori il limite statico (trasparente), dentro l'orizzonte (opaco), che il
    // marcher disegna in una seconda passata: anche lui ferma la camera (scelta
    // dell'utente, 2026-11-28; prima lo si attraversava). Con A = 1 e B = 0.9,
    // all'equatore (z = 0) l'orizzonte sta a sqrt(r+^2 + a^2) = 1.6947 dal
    // centro, r+ = 1 + sqrt(1 - 0.81), e il limite statico a sqrt(4 + 0.81).
    if (buildDriveScene(QStringLiteral("surfaces/Implicit/3D/Ergosphere.json"))) {
        const SurfaceObject &kerr = *gl->m_objects[1];
        const int before = kerr.driveProbe ? kerr.driveProbe->arrived : 0;
        m_mw->m_btnDrive->click();
        bool arrivedKerr = waitProbe(kerr, before);
        // All'equatore fra le due superfici, a 1.95 dal centro, verso il centro.
        const QMatrix4x4 toModel = kerr.model.inverted();
        const QVector3D start = kerr.model.map(QVector3D(1.95f, 0.0f, 0.0f));
        const QVector3D dir = (kerr.model.map(QVector3D()) - start).normalized();
        QMatrix4x4 m;
        m.translate(start);
        m.rotate(QQuaternion::fromDirection(-dir, kerr.model.mapVector(QVector3D(0.0f, 0.0f, 1.0f)).normalized()));
        gl->setEuclideanCameraPlacement(m);
        const int placed = kerr.driveProbe ? kerr.driveProbe->arrived : 0;
        arrivedKerr = arrivedKerr && waitProbe(kerr, placed);
        const bool innerRead = arrivedKerr && kerr.driveProbe->collider.field.inner.size()
                                                  == kerr.driveProbe->collider.field.values.size();
        const float startR = toModel.map(camPos()).length();
        float minR = startR;
        c.throttleUp = true;
        flyRendered(240, [&] { minR = std::min(minR, toModel.map(camPos()).length()); });
        c.throttleUp = false;
        const float endR = toModel.map(camPos()).length();
        const bool touching = drive->contact();
        const float scale = std::min({ kerr.model.column(0).toVector3D().length(),
                                       kerr.model.column(1).toVector3D().length(),
                                       kerr.model.column(2).toVector3D().length() });
        const float horizon = 1.6947f;
        const float stop = horizon + (CameraDrive::kMarcherNear * scale + r) / scale;   // dal centro, nel modello
        // Cio' che si vede: davanti l'orizzonte, non lo sfondo.
        gl->update();
        wait(100);
        const QImage frame = gl->grabFramebuffer();
        frame.save(m_outDir + QStringLiteral("/drive_inner_horizon.png"));
        const QColor centre = frame.pixelColor(frame.width() / 2, frame.height() / 2);
        const QColor bg = QColor::fromRgbF(gl->m_bgColor.x(), gl->m_bgColor.y(), gl->m_bgColor.z());
        const int seen = std::abs(centre.red() - bg.red()) + std::abs(centre.green() - bg.green())
                         + std::abs(centre.blue() - bg.blue());
        check(innerRead && std::abs(startR - 1.95f) < 0.01f && minR > stop - 0.01f && endR < stop + 0.01f && touching
                  && seen > 30,
              QStringLiteral("superficie interna (Ergosphere, Inner:): la sonda legge anche l'orizzonte; da %1 dal "
                             "centro, fra il limite statico e l'orizzonte, avanti verso il centro: la camera si ferma "
                             "a %2 (minimo %3; orizzonte a %4, attesa %5), a contatto, e al centro della vista c'e' "
                             "l'orizzonte (scarto dallo sfondo %6)")
                  .arg(double(startR)).arg(double(endR)).arg(double(minR)).arg(double(horizon)).arg(double(stop))
                  .arg(seen));
        const bool kerrStatic = !kerr.driveProbe->fieldEmpty && !kerr.driveProbe->fieldUsesTime
                                && !kerr.driveProbe->fieldUsesTexture;
        m_mw->stopDrive();
        // COSA LEGGE IL CAMPO: la sfera e Ergosphere non usano ne' il tempo ne'
        // la texture (non si rileggono col tempo), Pulsing Sphere and Six Tori
        // usa t (si rilegge).
        bool pulsingTime = false;
        if (buildDriveScene(QStringLiteral("surfaces/Implicit/3D/Pulsing Sphere and Six Tori.json"))) {
            const SurfaceObject &pulse = *gl->m_objects[1];
            m_mw->m_btnDrive->click();
            // La sonda della sua pipeline (l'oggetto puo' averne una della superficie di prima).
            const auto current = [&pulse] {
                return pulse.driveProbe && pulse.driveProbe->kind == DriveProbe::Implicit
                       && pulse.driveProbe->implicitGen == pulse.implicitPipelineGen;
            };
            for (int k = 0; k < 40 && !current(); ++k) {
                gl->update();
                wait(50);
            }
            pulsingTime = current() && pulse.driveProbe->fieldUsesTime && !pulse.driveProbe->fieldEmpty;
            m_mw->stopDrive();
        }
        check(kerrStatic && pulsingTime,
              QStringLiteral("cosa legge il campo: Ergosphere ne' tempo ne' texture (%1), Pulsing Sphere and Six Tori "
                             "il tempo (%2)").arg(kerrStatic ? 1 : 0).arg(pulsingTime ? 1 : 0));
    }

    // --- UNA SEZIONE 4D (Cross Sections): verso W cambia la sezione, e la sonda la rilegge
    if (buildDriveScene(QStringLiteral("surfaces/Implicit/Cross Sections/Duocylinder.json"))) {
        const SurfaceObject &duo = *gl->m_objects[1];
        const int before = duo.driveProbe ? duo.driveProbe->arrived : 0;
        m_mw->m_btnDrive->click();
        const bool first = waitProbe(duo, before);
        std::vector<float> values0 = first ? duo.driveProbe->collider.field.values : std::vector<float>();
        const QVector3D center0 = first ? duo.driveProbe->collider.field.center : QVector3D();
        const int afterFirst = first ? duo.driveProbe->arrived : 0;
        const bool movesW = m_mw->driveMovesW();
        c.wPlus = true;
        for (int i = 0; i < 60; ++i) drive->advance(dt);
        c.wPlus = false;
        for (int i = 0; i < 30; ++i) drive->advance(dt);
        const bool again = waitProbe(duo, afterFirst);
        float changed = 0.0f;
        if (again && duo.driveProbe->collider.field.values.size() == values0.size()
            && (duo.driveProbe->collider.field.center - center0).length() < 1e-6f) {
            for (size_t k = 0; k < values0.size(); ++k)
                if (std::abs(values0[k]) < 1e29f)
                    changed = std::max(changed, std::abs(duo.driveProbe->collider.field.values[k] - values0[k]));
        }
        check(first && movesW && again && changed > 1e-4f,
              QStringLiteral("sezione 4D (Duocylinder): verso W (X) la sezione cambia e la sonda la rilegge (il campo "
                             "nei nodi cambia fino a %1)").arg(double(changed)));
        m_mw->stopDrive();
    }

    // --- IN H3: la sfera (mesh, poi implicita) nel centro della scena ---------
    // La camera sull'asse z a 2 raggi dal centro, che guarda verso di lui; tutta
    // avanti. Si ferma a una distanza IPERBOLICA dal centro pari al raggio della
    // sfera (sigma = scala * raggi per unita': la mappa esponenziale conserva le
    // distanze dal centro) piu' il raggio della camera -- per l'implicita, piu'
    // i kMarcherNear del ray marcher.
    for (const QString &rel : { kSphere, QStringLiteral("surfaces/Implicit/3D/Sphere.json") }) {
        pressNew();
        m_discardOnPrompt = true;
        m_mw->startScene(MainWindow::SceneSpace::SpaceH3);
        wait(300);
        m_discardOnPrompt = false;
        m_mw->addShapeToScene(shapePath(rel));
        wait(800);
        if (!gl->hyperbolicSpace() || gl->objectCount() != 2) {
            check(false, QStringLiteral("H3: la scena con %1 non parte").arg(rel));
            continue;
        }
        const int index = gl->selectedObject();
        gl->setObjectPosition(QVector3D(0.0f, 0.0f, 0.0f));
        gl->setObjectScale(1.0f);
        gl->setSpinSpeed(0.0f);
        wait(200);
        const SurfaceObject &ball = *gl->m_objects[size_t(index)];
        const bool implicit = ball.engineMode == SurfaceObject::ModeImplicit;
        const double rpu = 1.0 / gl->hyperbolicCurvatureRadius();
        const double sigma = double(ball.scale) * rpu;
        const double rho = gl->driveCurvedRadius();
        const double expected = sigma + rho + (implicit ? CameraDrive::kMarcherNear * sigma : 0.0);
        const int before = ball.driveProbe ? ball.driveProbe->arrived : 0;
        m_mw->m_btnDrive->click();
        gl->setDriveCurvedCamera(H3::translation({ 0.0, 0.0, 2.0 }));
        const bool arrivedH3 = waitProbe(ball, before);
        const auto centreDistance = [&] { return H3::distance(H3::origin(), gl->hyperbolicCamera() * H3::origin()); };
        const double start = centreDistance();
        double minD = start;
        c.throttleUp = c.boost = true;
        pressRendered(300, [&] { minD = std::min(minD, centreDistance()); });
        c.throttleUp = c.boost = false;
        const double endD = centreDistance();
        const bool touching = drive->contact();
        const float surfaceDist = gl->driveSurfaceDistanceCurved();
        check(arrivedH3 && std::abs(start - 2.0) < 1e-3 && minD > expected - 0.003 && endD < expected + 0.01 && touching,
              QStringLiteral("H3, %1: dalla camera a %2 raggi dal centro, tutta avanti, si ferma a %3 raggi (attesi "
                             "%4: sfera %5 + camera %6%7; minimo %8), a contatto; distanza dalla superficie %9 unita'")
                  .arg(implicit ? QStringLiteral("sfera implicita") : QStringLiteral("sfera"))
                  .arg(start).arg(endD).arg(expected).arg(sigma).arg(rho)
                  .arg(implicit ? QStringLiteral(" + marcher %1").arg(CameraDrive::kMarcherNear * sigma) : QString())
                  .arg(minD).arg(double(surfaceDist)));
        m_mw->stopDrive();
    }

    // --- IN S3: la sfera (mesh, poi implicita) nel centro della scena ---------
    // Come in H3: la camera sull'asse z a 2 raggi dal centro, che guarda verso
    // di lui; tutta avanti, si ferma a sigma + rho dal centro (la mappa
    // esponenziale conserva le distanze dal centro anche in S3; l'implicita
    // anche i kMarcherNear del ray marcher). Poi DA DIETRO, PASSANDO PER
    // L'ANTIPODO: la camera a pi - 0.3 raggi dal centro, che guarda lontano da
    // lui; tutta avanti passa per l'antipodo del centro (li' la palla del
    // modello della sfera si chiude: si prendono tutti i suoi triangoli) e
    // arriva alla sfera dall'altra parte del cerchio massimo, fermandosi alla
    // stessa distanza. La sonda gira anche coi due disegni a istanze di S3.
    // Infine una Cross Section tagliata dalla sfera (Small Sphere, p = 0.5): la
    // sua sfera sta a 2 atan(sigma / 2 tan(acos(0.5) / 2)) dal centro (kCrossSectionS3).
    for (const QString &rel : { kSphere, QStringLiteral("surfaces/Implicit/3D/Sphere.json"),
                                QStringLiteral("scenes/S3/Cross Sections/Small Sphere.json") }) {
        pressNew();
        m_discardOnPrompt = true;
        m_mw->startScene(MainWindow::SceneSpace::SpaceS3);
        wait(300);
        m_discardOnPrompt = false;
        if (rel.startsWith(QLatin1String("scenes/"))) addSphericalSection(m_root + QLatin1Char('/') + rel);
        else                                          m_mw->addShapeToScene(shapePath(rel));
        wait(800);
        if (!gl->sphericalSpace() || gl->objectCount() != 2) {
            check(false, QStringLiteral("S3: la scena con %1 non parte").arg(rel));
            continue;
        }
        const int index = gl->selectedObject();
        gl->setObjectPosition(QVector3D(0.0f, 0.0f, 0.0f));
        gl->setObjectScale(1.0f);
        gl->setSpinSpeed(0.0f);
        wait(200);
        const SurfaceObject &ball = *gl->m_objects[size_t(index)];
        const bool implicit = ball.engineMode == SurfaceObject::ModeImplicit;
        const double sigma = double(ball.scale) / gl->curvatureRadius();
        const double rho = gl->driveCurvedRadius();
        const bool section = gl->sphericalSection(ball);
        const double ballR = section ? 2.0 * std::atan(0.5 * sigma * std::tan(0.5 * std::acos(0.5))) : sigma;
        const double expected = ballR + rho + (implicit ? CameraDrive::kMarcherNear * sigma : 0.0);
        for (int approach = 0; approach < 2; ++approach) {
            const bool behind = approach == 1;
            // Ogni volta da fermi: la crociera resta lasciato il comando, e
            // nell'attesa della sonda la camera volerebbe gia'.
            m_mw->m_btnDrive->click();
            const int before = ball.driveProbe ? ball.driveProbe->arrived : 0;
            gl->setDriveCurvedCamera(behind ? S3::translation({ 0.0, 0.0, M_PI - 0.3 }) * S3::rotation({ 0.0, 1.0, 0.0 }, M_PI)
                                            : S3::translation({ 0.0, 0.0, 2.0 }));
            // La mesh non si rilegge spostando la camera (la posa e' della CPU):
            // la seconda volta basta il collider della prima. L'implicita si'
            // (il cubo della griglia segue la camera).
            const bool arrived = waitProbe(ball, before) || (!implicit && behind && gl->driveColliderUsable(ball));
            const auto centreDistance = [&] { return S3::distance(S3::origin(), gl->curvedCamera() * S3::origin()); };
            const double start = centreDistance();
            double minD = start, maxD = start;
            c.throttleUp = c.boost = true;
            pressRendered(behind ? 700 : 300, [&] {
                minD = std::min(minD, centreDistance());
                maxD = std::max(maxD, centreDistance());
            });
            c.throttleUp = c.boost = false;
            const double endD = centreDistance();
            const bool touching = drive->contact();
            const float surfaceDist = gl->driveSurfaceDistanceCurved();
            const bool viaAntipode = !behind || maxD > M_PI - 0.02;
            // CIO' CHE SI VEDE: a contatto, al centro della vista la parete, non
            // la nebbia (il colore di fondo): il near della guida non la taglia.
            gl->update();
            wait(100);
            const QImage frame = gl->grabFramebuffer();
            frame.save(m_outDir + QStringLiteral("/drive_s3_wall_%1_%2.png")
                                      .arg(section ? QStringLiteral("section") : implicit ? QStringLiteral("implicit") : QStringLiteral("mesh"))
                                      .arg(behind ? QStringLiteral("behind") : QStringLiteral("front")));
            const QColor centre = frame.pixelColor(frame.width() / 2, frame.height() / 2);
            const QColor bg = QColor::fromRgbF(gl->m_bgColor.x(), gl->m_bgColor.y(), gl->m_bgColor.z());
            const int seen = std::abs(centre.red() - bg.red()) + std::abs(centre.green() - bg.green())
                             + std::abs(centre.blue() - bg.blue());
            check(arrived && minD > expected - 0.003 && endD < expected + 0.01 && touching && viaAntipode && seen > 30,
                  QStringLiteral("S3, %1, %2: dalla camera a %3 raggi dal centro, tutta avanti, si ferma a %4 raggi "
                                 "(attesi %5: sfera %6 + camera %7%8; minimo %9, massimo %10), a contatto (%11); "
                                 "distanza dalla superficie %12 unita'; al centro della vista la parete (scarto dallo "
                                 "sfondo %13)")
                      .arg(section ? QStringLiteral("Cross Section") : implicit ? QStringLiteral("sfera implicita") : QStringLiteral("sfera"))
                      .arg(behind ? QStringLiteral("da dietro, passando per l'antipodo") : QStringLiteral("di fronte"))
                      .arg(start).arg(endD).arg(expected).arg(ballR).arg(rho)
                      .arg(implicit ? QStringLiteral(" + marcher %1").arg(CameraDrive::kMarcherNear * sigma) : QString())
                      .arg(minD).arg(maxD).arg(touching ? 1 : 0).arg(double(surfaceDist)).arg(seen));
            m_mw->stopDrive();
        }
    }

    // --- DENTRO UNA SUPERFICIE DI S3 (S3_NATIVE): la gabbia del 24-cell --------
    // Sedici tubi di raggio A gradi attorno a cerchi massimi, aperti agli
    // incroci dal taglio. La camera sull'asse di quello del piano ortogonale a
    // (1,1,1) con w = 0, a meta' fra due nodi: tutta avanti fa il giro dello
    // spazio e torna al punto di partenza senza uscire dall'asse e senza urti;
    // di lato si ferma al raggio del tubo meno quello della camera.
    {
        const QString cage = shapePath(QStringLiteral("surfaces/Parametric/Surfaces/Multi Meshes/S3/24-Cell Cage.json"));
        pressNew();
        m_discardOnPrompt = true;
        m_mw->startScene(MainWindow::SceneSpace::SpaceS3);
        wait(300);
        m_discardOnPrompt = false;
        m_mw->addShapeToScene(cage);
        wait(1500);
        if (gl->objectCount() != 2 || !gl->objectSphericalNative(1)) {
            check(false, QStringLiteral("S3: la gabbia del 24-cell non entra come superficie di S3 (popup: %1)").arg(m_lastPopup.simplified()));
        } else {
            m_mw->selectSceneObject(1);
            GLWidget::Orientation identity;
            identity.omega = identity.phi = identity.psi = 0.0f;
            gl->resetOrientation(identity);
            const SurfaceObject &tubes = *gl->m_objects[1];
            const double radius = qDegreesToRadians(double(tubes.engine->getValA()));
            const double s2 = std::sqrt(2.0), s3 = std::sqrt(3.0), s6 = std::sqrt(6.0);
            const double e[4] = { 1 / s2, -1 / s2, 0, 0 }, f[4] = { 1 / s6, 1 / s6, -2 / s6, 0 };
            const double normal[4] = { 1 / s3, 1 / s3, 1 / s3, 0 };
            S3::Matrix on;   // colonne: destra, alto, dietro, posizione
            const double cu = std::cos(M_PI / 6.0), su = std::sin(M_PI / 6.0);
            for (int i = 0; i < 4; ++i) {
                on.m[i][0] = normal[i];
                on.m[i][1] = i == 3 ? 1.0 : 0.0;
                on.m[i][2] = su * e[i] - cu * f[i];
                on.m[i][3] = cu * e[i] + su * f[i];
            }
            const S3::Vec4 home = on * S3::origin();
            m_mw->m_btnDrive->click();
            const int before = tubes.driveProbe ? tubes.driveProbe->arrived : 0;
            gl->setDriveCurvedCamera(on);
            const bool arrived = waitProbe(tubes, before);
            const auto offAxis = [&] {   // la distanza dall'asse del tubo
                const S3::Vec4 q = gl->curvedCamera() * S3::origin();
                const double h = (q.x + q.y + q.z) / s3;
                return std::asin(std::min(std::hypot(h, q.w), 1.0));
            };
            double far = 0.0, worst = 0.0, back = M_PI, length = 0.0;
            int contacts = 0, steps = 0;
            qint64 busy = 0;
            S3::Vec4 last = home;
            c.throttleUp = c.boost = true;
            while (length < 2.0 * M_PI + 0.05 && steps < 6000) {
                QElapsedTimer clock;
                clock.start();
                drive->advance(dt);
                busy += clock.nsecsElapsed();
                ++steps;
                const S3::Vec4 q = gl->curvedCamera() * S3::origin();
                length += S3::distance(last, q);
                last = q;
                far = std::max(far, S3::distance(home, q));
                if (length > M_PI) back = std::min(back, S3::distance(home, q));
                worst = std::max(worst, offAxis());
                if (drive->contact()) ++contacts;
            }
            c.throttleUp = c.boost = false;
            const double ms = 1e-6 * double(busy) / std::max(steps, 1);
            check(arrived && far > M_PI - 0.05 && back < 0.05 && worst < 0.01 && contacts == 0 && ms < 8.0,
                  QStringLiteral("S3, dentro un tubo del 24-cell: sempre dritto, il giro dello spazio (lontano fino a %1 raggi, "
                                 "tornato a %2) in %3 passi, sull'asse (scarto %4), %5 contatti; %6 ms per passo")
                      .arg(far).arg(back).arg(steps).arg(worst).arg(contacts).arg(ms, 0, 'f', 2));
            m_mw->stopDrive();
            m_mw->m_btnDrive->click();
            gl->setDriveCurvedCamera(on * S3::rotation({ 0.0, 1.0, 0.0 }, -M_PI / 2.0));   // verso la parete
            wait(300);
            c.throttleUp = true;
            pressRendered(300, [] {});
            c.throttleUp = false;
            const double stop = offAxis(), expected = radius - double(gl->driveCurvedRadius());
            const bool touching = drive->contact();
            gl->grabFramebuffer().save(m_outDir + QStringLiteral("/drive_s3_cage_wall.png"));
            check(touching && std::abs(stop - expected) < 0.006,
                  QStringLiteral("S3, dentro un tubo del 24-cell, verso la parete: si ferma a %1 raggi dall'asse (attesi %2: tubo "
                                 "%3 - camera)").arg(stop).arg(expected).arg(radius));
            m_mw->stopDrive();
        }
    }

    // --- DENTRO IL TUBO DI UNA CROSS SECTION DI S3 (segnalata dall'utente il
    // 2026-12-21) ---------------------------------------------------------------
    // T3 from Multi-Twisted Torus nella scena S3 (raggio di curvatura 4) con le
    // costanti della scena dell'utente (A 0.8, B 0.15, C 0.34, D 5) e scala 0.6:
    // un tubo ovale ritorto, largo ~0.15 unita', attorno a un cerchio massimo.
    // La palla della camera era di 0.03 RAGGI (0.12 unita'), quasi larga quanto
    // il tubo; ora e' di 0.03 unita' (driveCurvedRadius). In 900 passi di virate
    // contro le pareti la camera resta dove il campo della sezione e' negativo.
    // (Nella scena dell'utente usciva per la spinta degli oggetti in moto contro
    // le pareti ammaccate: lo schiacciamento, provato sui fogli piu' sopra.)
    {
        const QString t3 = shapePath(QStringLiteral("surfaces/Implicit/Cross Sections/T3 from Multi-Twisted Torus.json"));
        pressNew();
        m_discardOnPrompt = true;
        m_mw->startScene(MainWindow::SceneSpace::SpaceS3);
        wait(300);
        m_discardOnPrompt = false;
        m_mw->addShapeToScene(t3);
        wait(1500);
        if (gl->objectCount() != 2 || !gl->sphericalSection(*gl->m_objects[1])) {
            check(false, QStringLiteral("S3: T3 from Multi-Twisted Torus non entra come sezione della sfera (popup: %1)")
                             .arg(m_lastPopup.simplified()));
        } else {
            m_mw->selectSceneObject(1);
            setConstantByField(QStringLiteral("B"), QStringLiteral("0.15"));
            setConstantByField(QStringLiteral("C"), QStringLiteral("0.34"));
            setConstantByField(QStringLiteral("D"), QStringLiteral("5"));
            gl->setObjectScale(0.6f);
            wait(300);
            SurfaceObject &tube = *gl->m_objects[1];
            const double A = tube.engine->getValA(), B = tube.engine->getValB();
            const double C = tube.engine->getValC(), D = tube.engine->getValD();
            const double sigma = double(tube.scale) * gl->curvedK();
            const double lambda = std::min(0.5 * sigma, 1.0);
            // Il campo nel punto del modello: la mappa di kCrossSectionS3, poi
            // l'equazione della Shape.
            const auto field = [&](const QVector3D &m) {
                const double L = double(m.length());
                const double a = std::sin(0.5 * sigma * L), b = lambda * std::cos(0.5 * sigma * L), n = a * a + b * b;
                const double k = L > 1e-6 ? 2.0 * a * b / (n * L) : sigma / lambda;
                const double x = m.x() * k, y = m.y() * k, z = m.z() * k, p = (b * b - a * a) / n;
                const double ph = std::atan2(y, x);
                const double s = std::sqrt((std::hypot(x, y) - A) * (std::hypot(x, y) - A) + z * z + p * p);
                const double w = p * std::cos(D * ph) - z * std::sin(D * ph);
                return std::sqrt((s - B) * (s - B) + w * w) - C;
            };
            const auto modelCam = [&] {
                QVector3D p;
                float unit = 1.0f;
                gl->driveCameraInModel(tube, &p, &unit);
                return p;
            };
            const Curved::Space g = gl->curvedGeometry();
            m_mw->m_btnDrive->click();
            const int before = tube.driveProbe ? tube.driveProbe->arrived : 0;
            // Sull'asse del tubo (l'equatore della sezione, 2 atan(lambda) raggi
            // dal centro dell'oggetto), guardando lungo l'asse.
            gl->setDriveCurvedCamera(gl->curvedObjectPlacement(1) * g.translation({ 2.0 * std::atan(lambda), 0.0, 0.0 })
                                     * g.rotation({ 1.0, 0.0, 0.0 }, M_PI / 2.0));
            const bool arrived = waitProbe(tube, before);
            const double start = field(modelCam());
            quint32 rng = 12345u;
            int outside = 0, contacts = 0;
            double worst = -1e9;
            const int steps = 900;
            for (int i = 0; i < steps; ++i) {
                if (i % 30 == 0) {   // una virata nuova ogni mezzo secondo
                    c.yawLeft = c.yawRight = c.pitchUp = c.pitchDown = c.rollLeft = false;
                    rng = rng * 1664525u + 1013904223u;
                    const int pick = int((rng >> 16) % 7u);
                    if (pick == 0) c.yawLeft = true;
                    else if (pick == 1) c.yawRight = true;
                    else if (pick == 2) c.pitchUp = true;
                    else if (pick == 3) c.pitchDown = true;
                    else if (pick == 4) c.rollLeft = true;
                }
                c.throttleUp = i < 40;
                drive->advance(dt);
                gl->update();
                wait(4);   // le letture della sonda arrivano col disegno
                const double f = field(modelCam());
                worst = std::max(worst, f);
                if (f > 0.0) ++outside;
                if (drive->contact()) ++contacts;
            }
            c.yawLeft = c.yawRight = c.pitchUp = c.pitchDown = c.rollLeft = c.throttleUp = false;
            check(arrived && start < -0.1 && outside == 0 && contacts > 50,
                  QStringLiteral("S3, dentro il tubo di T3 from Multi-Twisted Torus (scala 0.6, palla di %1 raggi): %2 passi "
                                 "di virate, %3 a contatto, %4 fuori dal tubo (campo alla partenza %5, massimo %6)")
                      .arg(double(gl->driveCurvedRadius())).arg(steps).arg(contacts).arg(outside).arg(start).arg(worst));
            m_mw->stopDrive();
        }
    }

    // --- MOVING TORUS RIDE (scena H3, segnalata dall'utente il 2026-11-26) ----
    // Il toro si muove su un path; sfera, nodo e perlina hanno lui per
    // riferimento. Con DRIVE si entrava e usciva dal toro.
    {
        pressNew();
        m_discardOnPrompt = true;
        const bool loaded = m_mw->loadSceneFile(m_root + QStringLiteral("/scenes/H3/Moving Torus Ride.json"));
        // IL TEMPO A MANO, come nel loop del REC: fermi gli orologi dal vivo
        // (i path degli oggetti), le rotazioni e il tick della guida; a ogni
        // passo tutto avanza dello stesso dt (flyVirtual). Dal vivo il toro
        // correva col tempo vero e la camera a passi fissi, piu' il tick: dove
        // fosse il toro all'arrivo dipendeva dal carico della macchina, e i
        // passi a contatto col tubo andavano da 10 a 30 (2026-11-27).
        gl->setExternalClockActive(true);
        gl->setClocksDrivenByRecorder(true);
        auto liveClocks = qScopeGuard([gl] {
            gl->setClocksDrivenByRecorder(false);
            gl->setExternalClockActive(false);
        });
        const QSignalBlocker noDriveTick(drive->m_timer);
        const auto flyVirtual = [&](int steps, const std::function<void()> &each) {
            for (int i = 0; i < steps; ++i) {
                gl->advanceClocksBy(dt);
                if (gl->anyObjectRotating()) gl->advanceRotationsBy(dt);
                m_mw->advanceGeodesicObjectsBy(dt);
                drive->advance(dt);
                each();
                gl->update();
                wait(17);
            }
        };
        wait(1500);
        m_discardOnPrompt = false;
        m_mw->m_btnDrive->click();
        for (int k = 0; k < 40; ++k) {
            gl->update();
            wait(50);
        }
        QStringList objects;
        for (size_t k = 0; k < gl->m_objects.size(); ++k) {
            const SurfaceObject &o = *gl->m_objects[k];
            objects << QStringLiteral("%1: sonda %2, letture %3, tipo %4, nodi %5, usabile %6")
                           .arg(k)
                           .arg(o.driveProbe ? 1 : 0)
                           .arg(o.driveProbe ? o.driveProbe->arrived : 0)
                           .arg(o.driveProbe ? int(o.driveProbe->kind) : -1)
                           .arg(o.driveProbe && !o.driveProbe->collider.parts.empty()
                                    ? o.driveProbe->collider.parts.front().points.size() : 0)
                           .arg(gl->driveColliderUsable(o) ? 1 : 0);
        }
        float minDist = 1e30f;
        int contacts = 0;
        c.throttleUp = true;
        flyVirtual(360, [&] {
            minDist = std::min(minDist, gl->driveSurfaceDistanceCurved());
            if (drive->contact()) ++contacts;
        });
        c.throttleUp = false;
        // Mai dentro piu' di meta' raggio: la perlina corre sul suo path a ~3
        // unita' al secondo, quasi un raggio della camera a frame, e fra un
        // passo e l'altro entra nella sfera della camera prima che la spinta la
        // riporti fuori (il limite di drivePushOut).
        const float rhoForward = float(gl->driveCurvedRadius() * gl->hyperbolicCurvatureRadius());
        check(loaded && gl->hyperbolicSpace() && minDist > 0.5f * rhoForward,
              QStringLiteral("Moving Torus Ride (H3): avanti 6 s fra gli oggetti in moto, mai dentro una superficie "
                             "piu' di meta' raggio (distanza minima %1, raggio %2, %3 passi a contatto) [%4]")
                  .arg(double(minDist)).arg(double(rhoForward)).arg(contacts).arg(objects.join(QStringLiteral("; "))));
        // Le sonde degli oggetti, compilate una per fotogramma (2026-11-28), ci sono tutte.
        {
            int usable = 0;
            for (size_t k = 1; k < gl->m_objects.size(); ++k) usable += gl->driveColliderUsable(*gl->m_objects[k]) ? 1 : 0;
            check(usable == int(gl->m_objects.size()) - 1,
                  QStringLiteral("Moving Torus Ride (H3): le sonde degli oggetti, compilate una per fotogramma, ci sono "
                                 "tutte (%1 su %2)").arg(usable).arg(gl->m_objects.size() - 1));
        }
        // CONTRO IL TUBO DEL TORO, da fuori: la camera a 0.6 (unita' del modello)
        // dall'equatore esterno, che lo guarda lungo la normale; tutta avanti.
        // Il toro intanto si muove sul suo path.
        int torus = -1;
        for (size_t k = 1; k < gl->m_objects.size(); ++k)
            if (gl->m_objects[k]->engine && gl->m_objects[k]->engine->getMeshParts().size() == 1
                && gl->m_objects[k]->scale > 2.0f)
                torus = int(k);
        if (torus > 0) {
            const SurfaceObject &t = *gl->m_objects[size_t(torus)];
            const double rpu = 1.0 / gl->hyperbolicCurvatureRadius();
            const double sigma = double(t.scale) * rpu;
            const double outer = double(t.mathParams.x() + t.mathParams.y());
            const H3::Matrix P = gl->hyperbolicObjectPlacement(torus);
            const H3::Vec4 target = P * H3::expAtOrigin({ outer * sigma, 0.0, 0.0 });
            const H3::Vec4 from = P * H3::expAtOrigin({ (outer + 0.6) * sigma, 0.0, 0.0 });
            gl->setDriveCurvedCamera(H3::frameTowards(from, target) * H3::rotation({ 0.0, 1.0, 0.0 }, M_PI));
            const float rhoScene = float(gl->driveCurvedRadius() * gl->hyperbolicCurvatureRadius());
            const float startDist = gl->driveSurfaceDistanceCurved();
            float minTube = 1e30f;
            int tubeContacts = 0;
            const H3::Vec4 torusFrom = gl->hyperbolicObjectPlacement(torus) * H3::origin();
            c.throttleUp = c.boost = true;
            flyVirtual(240, [&] {
                minTube = std::min(minTube, gl->driveSurfaceDistanceCurved());
                if (drive->contact()) ++tubeContacts;
            });
            c.throttleUp = c.boost = false;
            // Il toro si e' mosso davvero (gli orologi a mano lo portano sul suo path).
            const double torusMoved = H3::distance(torusFrom, gl->hyperbolicObjectPlacement(torus) * H3::origin())
                                      * gl->hyperbolicCurvatureRadius();
            check(tubeContacts > 10 && minTube > rhoScene - tol && torusMoved > 0.1,
                  QStringLiteral("Moving Torus Ride (H3): contro il tubo del toro che si muove (di %5 in 4 s), la camera "
                                 "si ferma sulla parete (distanza dalla superficie: all'inizio %1, minima %2, raggio "
                                 "della camera %3; %4 passi a contatto)")
                      .arg(double(startDist)).arg(double(minTube)).arg(double(rhoScene)).arg(tubeContacts)
                      .arg(torusMoved));
        } else {
            check(false, QStringLiteral("Moving Torus Ride: il toro non c'e'"));
        }
        m_mw->stopDrive();
    }

    // --- IN UNA SCENA: una sfera spostata (1.5, 0, 0) e rimpicciolita a meta' -
    if (!buildScene(false, { kSphere })) return;
    const int index = gl->selectedObject();
    gl->setObjectPosition(QVector3D(1.5f, 0.0f, 0.0f));
    gl->setObjectScale(0.5f);
    m_mw->selectSceneObject(0);
    gl->setCameraPos(QVector3D(1.5f, 0.0f, 4.0f));
    gl->setCameraYaw(0.0f);
    gl->setCameraPitch(0.0f);
    gl->setCameraRoll(0.0f);
    wait(100);
    const SurfaceObject &small = *gl->m_objects[size_t(index)];
    const int smallBefore = small.driveProbe ? small.driveProbe->arrived : 0;
    m_mw->m_btnDrive->click();
    const bool sceneArrived = waitProbe(small, smallBefore);
    const QVector3D center(1.5f, 0.0f, 0.0f);
    const bool sceneAimed = (camPos() - QVector3D(1.5f, 0.0f, 4.0f)).length() < 1e-3f
                            && QVector3D::dotProduct(camFront(), QVector3D(0.0f, 0.0f, -1.0f)) > 0.999f;
    c.throttleUp = true;
    c.boost = true;
    float sceneMin = (camPos() - center).length();
    for (int i = 0, pressed = 0; i < 360 && pressed < kPressSteps; ++i) {
        drive->advance(dt);
        sceneMin = std::min(sceneMin, (camPos() - center).length());
        if (drive->contact()) ++pressed;
    }
    c.throttleUp = c.boost = false;
    const float sceneStop = (camPos() - center).length();
    check(sceneArrived && sceneAimed && sceneMin > 0.5f + r - tol && sceneStop < 0.5f + r + 0.005f,
          QStringLiteral("scena: contro la sfera spostata e rimpicciolita la camera si ferma a %1 dal suo centro "
                         "(raggio 0.5 + %2, minimo %3)")
              .arg(double(sceneStop)).arg(double(r)).arg(double(sceneMin)));
    m_mw->stopDrive();
    pressNew();
}

// LA SONDA SU TUTTA LA LIBRERIA (sezione a parte, drive-collision-audit, fuori
// dalla suite: qualche minuto). Ogni superficie parametrica, a guida accesa:
// la sonda compila, il taglio con lei se il preset ne ha uno, la lettura
// arriva e porta nodi validi. Una sonda che non compila non si vede: quella
// superficie non fermerebbe la camera e basta.
void ScenarioTest::runDriveCollisionAuditScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Guida libera: la sonda degli urti su tutte le superfici (parametriche e "
                                  "implicite) =="));
    QStringList files;
    for (const QString &dir : { QStringLiteral("/surfaces/Parametric"), QStringLiteral("/surfaces/Implicit") }) {
        QDirIterator it(m_root + dir, { QStringLiteral("*.json") }, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) files << QDir(m_root).relativeFilePath(it.next());
    }
    files.sort();
    m_mw->m_drive->controls().collisions = true;
    QStringList problems;
    int read = 0, tubes = 0, customs = 0, cuts = 0, implicits = 0, outside = 0;
    for (const QString &rel : std::as_const(files)) {
        // La guida vola solo nelle scene: ogni superficie come oggetto di una
        // scena 3D o 4D (buildDriveScene). Un ray marching di un'altra
        // geometria non entra in nessuna delle due.
        const QString path = shapePath(rel);
        const LibraryItem *d = m_mw->m_libraryManager.getSurfaceByPath(path);
        if (d && d->isImplicitMode && !MainWindow::itemGeometry(*d, path).isEmpty()) {
            ++outside;
            continue;
        }
        if (!buildDriveScene(rel)) {
            problems << rel + QStringLiteral(": non entra in una scena");
            continue;
        }
        const SurfaceObject &o = *gl->m_objects[1];
        // Una lettura arrivata (una superficie animata ne chiede una a ogni frame:
        // non si aspetta che non ce ne sia una in corso).
        const auto waitArrival = [&](int before) {
            for (int k = 0; k < 80; ++k) {
                if (o.driveProbe && o.driveProbe->arrived > before) return true;
                gl->update();
                wait(50);
            }
            return false;
        };
        m_mw->m_btnDrive->click();
        bool arrived = waitArrival(o.driveProbe ? o.driveProbe->arrived : 0);
        // Un'implicita col cubo di taglio lontano dalla camera: attorno a lei non
        // c'e' superficie (il marcher non disegna fuori dal cubo). La camera al
        // centro del cubo, e si rilegge.
        const auto noValues = [&] {
            const std::vector<float> &values = o.driveProbe->collider.field.values;
            return std::none_of(values.begin(), values.end(), [](float v) { return std::abs(v) < 1e29f; });
        };
        if (arrived && o.driveProbe->kind == DriveProbe::Implicit && noValues()) {
            QMatrix4x4 m;
            m.translate(o.model.map(QVector3D((o.xMin + o.xMax) * 0.5f, (o.yMin + o.yMax) * 0.5f, (o.zMin + o.zMax) * 0.5f)));
            gl->setEuclideanCameraPlacement(m);
            arrived = waitArrival(o.driveProbe->arrived);
        }
        const bool hasCut = o.engine && !o.engine->getCutoutCodeGLSL().trimmed().isEmpty();
        if (!arrived) {
            problems << rel + QStringLiteral(": nessuna lettura (%1)")
                                  .arg(!o.driveProbe ? QStringLiteral("nessuna sonda")
                                       : o.driveProbe->failed ? QStringLiteral("non compilata")
                                                              : QStringLiteral("in attesa"));
        } else {
            ++read;
            const DriveProbe &p = *o.driveProbe;
            if (p.kind == DriveProbe::Tube) ++tubes;
            if (p.kind == DriveProbe::Custom) ++customs;
            if (p.kind == DriveProbe::Implicit) {
                // Il campo attorno alla camera: qualche nodo con un valore vero.
                ++implicits;
                if (noValues())
                    problems << rel + QStringLiteral(": campo senza valori (%1 nodi)").arg(p.collider.field.values.size());
            } else {
                if (hasCut && p.kind != DriveProbe::Custom) {
                    if (p.cutCompiled) ++cuts;
                    else problems << rel + QStringLiteral(": il taglio non compila nella sonda");
                }
                size_t valid = 0, nodes = 0;
                for (const DriveColliderPart &part : p.collider.parts) {
                    nodes += part.valid.size();
                    valid += size_t(std::count(part.valid.begin(), part.valid.end(), (unsigned char)1));
                }
                if (valid == 0) problems << rel + QStringLiteral(": nessun nodo valido (%1 nodi)").arg(nodes);
            }
        }
        m_mw->stopDrive();
    }
    check(problems.isEmpty() && read > 0,
          QStringLiteral("%1 superfici: la sonda legge %2 (implicite %6, tubi %3, mesh custom %4, col taglio %5; "
                         "ray marching di un'altra geometria, fuori dalle scene, %7)%8")
              .arg(files.size()).arg(read).arg(tubes).arg(customs).arg(cuts).arg(implicits).arg(outside)
              .arg(problems.isEmpty() ? QString() : QStringLiteral("; problemi: ") + problems.join(QStringLiteral("; "))));
    pressNew();
}

// LE FINESTRE DEI COMANDI (Help, ControlsWindow): tutte e due hanno
// la sezione della guida libera, con le sue figure (controlswindow_drive.inc);
// nel Game Controller il triangolo accende DRIVE invece della proiezione. Che
// ogni figura delle pagine si disegni lo controlla gia' la sezione comune
// controls-windows.
void ScenarioTest::runDriveControlsWindowScenarios()
{
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Guida libera nelle finestre dei comandi (Help) =="));
    for (const auto kind : { ControlsWindow::MouseTouch, ControlsWindow::GameController }) {
        ControlsWindow *w = ControlsWindow::open(m_mw, kind);
        wait(300);
        const QString text = w->browser()->toPlainText();
        const QString html = w->browser()->toHtml();
        const QStringList drivePicts = { QStringLiteral("pict:drive-throttle@"), QStringLiteral("pict:drive-stop@") };
        bool hasPicts = true;
        for (const QString &pict : drivePicts) hasPicts = hasPicts && html.contains(pict);
        check(text.contains(QStringLiteral("Free flight (DRIVE)")) && hasPicts && w->missingPictograms().isEmpty(),
              QStringLiteral("%1: sezione della guida libera, figure del volo disegnate (mancanti: %2)")
                  .arg(ControlsWindow::title(kind), w->missingPictograms().join(QStringLiteral(", "))));
        if (kind == ControlsWindow::GameController) {
            check(text.contains(QStringLiteral("DRIVE on / off")) && !text.contains(QStringLiteral("Perspective / Orthographic")),
                  QStringLiteral("Game Controller: il triangolo accende e spegne DRIVE, non cambia la proiezione"));
            // Le domande dell'utente (2026-11-27): dov'e' la rotella, cosa
            // fanno L1/R1, cos'e' L3; e ogni comando col suo gesto del mouse o
            // tasto accanto (i segni "=" della tabella del volo).
            const QString drive = text.mid(text.indexOf(QStringLiteral("Free flight (DRIVE)")));
            check(drive.contains(QStringLiteral("R2 / L2 are the mouse wheel"))
                      && drive.contains(QStringLiteral("R2 faster, L2 slower"))
                      && drive.contains(QStringLiteral("it stays"))
                      && drive.contains(QStringLiteral("looks like a zoom"))
                      && drive.contains(QStringLiteral("L3: press the left stick down"))
                      && drive.count(QLatin1Char('=')) >= 11 && html.contains(QStringLiteral("pict:key-rf@")),
                  QStringLiteral("Game Controller: R2 / L2 sono la rotella (la velocita', fuori lo zoom), la velocita' "
                                 "resta, W da fuori sembra uno zoom, L3 e' lo stick premuto; ogni comando del volo = "
                                 "il suo gesto del mouse o tasto (%1 segni =)").arg(drive.count(QLatin1Char('='))));
            check(drive.contains(QStringLiteral("inertia on / off")) && html.contains(QStringLiteral("pict:key-v@")),
                  QStringLiteral("Game Controller: l'inerzia, con la croce di lato"));
        } else {
            check(html.contains(QStringLiteral("pict:touch-inertia@")) && html.contains(QStringLiteral("pict:key-v@")),
                  QStringLiteral("Mouse & Touch: l'inerzia, col tasto V e il suo tastino"));
            check(html.contains(QStringLiteral("pict:key-ws@")) && html.contains(QStringLiteral("pict:thumb-right-h@")),
                  QStringLiteral("Mouse & Touch: tastiera, mouse e dita della guida libera"));
        }
        w->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        wait(150);
    }
}

// IL TOCCO (iPhone, iPad): gli stick che nascono sotto il dito, i tastini sulla
// vista e il doppio tocco, coi QTouchEvent veri che arrivano alla vista. Sul
// desktop i comandi a tocco si accendono a mano (m_driveTouchUiForced).
void ScenarioTest::runDriveTouchScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    CameraDrive *drive = m_mw->m_drive;
    DriveControls &c = drive->controls();
    const float dt = 1.0f / 60.0f;
    auto fly = [&](int frames) { for (int i = 0; i < frames; ++i) drive->advance(dt); };
    auto camPos = [&]() { return gl->cameraPlacement().column(3).toVector3D(); };
    auto camUp = [&]() { return gl->cameraPlacement().column(1).toVector3D().normalized(); };
    struct Finger { int id; QEventPoint::State state; QPointF at; };
    auto touch = [&](QEvent::Type type, const QList<Finger> &fingers) {
        QList<QEventPoint> points;
        for (const Finger &f : fingers) {
            QEventPoint pt(f.id, f.state, f.at, gl->mapToGlobal(f.at));
            QMutableEventPoint::setPosition(pt, f.at);
            points << pt;
        }
        QTouchEvent e(type, nullptr, Qt::NoModifier, points);
        QCoreApplication::sendEvent(gl, &e);
    };
    const qreal R = CameraDrive::kTouchStickRadius;
    const float kAxis = float((50.0 - 4.0) / (R - 4.0));   // 50 punti dallo stick, zona morta 4

    if (!buildDriveScene(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) return;
    m_mw->m_driveTouchUiForced = true;
    m_mw->m_btnDrive->click();
    QWidget *overlay = gl->findChild<QWidget *>(QStringLiteral("driveTouchOverlay"));
    // Con un pad collegato davvero (un DualSense in Bluetooth) l'indicatore dice
    // i comandi del pad, che vincono sul tocco (refreshDriveHud): e' voluto.
    const bool padConnected = m_mw->m_gamepad && m_mw->m_gamepad->isConnected();
    const QString legend = padConnected ? QStringLiteral("Left stick") : QStringLiteral("Left thumb");
    // Quattro tastini: la guida seleziona l'ambiente (2026-12-11), che in una scena
    // 3D non va verso W; i sei, con W+ e W-, nel 4D (in fondo).
    check(m_mw->driveRunning() && gl->driveTouchButtons() == CameraDrive::TouchWPlus && overlay
              && overlay->isVisible() && m_mw->m_driveHud->text().contains(legend),
          QStringLiteral("DRIVE coi comandi a tocco: stick e quattro tastini (urti, inerzia, +, -; in una scena 3D l'ambiente non "
                         "va verso W) disegnati sulla vista, l'indicatore dice i comandi %1 (guida %2, tastini %3, "
                         "pannello %4)")
              .arg(padConnected ? QStringLiteral("del pad collegato") : QStringLiteral("a tocco"))
              .arg(m_mw->driveRunning() ? 1 : 0).arg(gl->driveTouchButtons())
              .arg(!overlay ? QStringLiteral("assente") : overlay->isVisible() ? QStringLiteral("visibile")
                                                                                  : QStringLiteral("nascosto")));

    // Lo stick sinistro, dove si appoggia il pollice, come quello del pad
    // (scelta dell'utente, 2026-11-28): in su la camera sale lungo il suo
    // alto, e lasciato il dito si ferma; la crociera non cambia.
    const QPointF left(gl->width() * 0.25, gl->height() * 0.6);
    {
        fly(90);   // ferma
        const float cruise0 = drive->current().cruise;
        const QVector3D p0 = camPos();
        const QVector3D upAxis = camUp();
        touch(QEvent::TouchBegin, { { 1, QEventPoint::Pressed, left } });
        touch(QEvent::TouchUpdate, { { 1, QEventPoint::Updated, left + QPointF(0.0, -50.0) } });
        const float leftY = c.touchLeftY;
        const bool leftStick = c.touchLeft && c.touchLeftOrigin == left && std::abs(leftY + kAxis) < 1e-3f
                               && c.touchLeftX == 0.0f;
        fly(60);
        const float rose = QVector3D::dotProduct(camPos() - p0, upAxis);
        touch(QEvent::TouchEnd, { { 1, QEventPoint::Released, left + QPointF(0.0, -50.0) } });
        fly(60);
        const QVector3D p1 = camPos();
        fly(30);
        const float drift = (camPos() - p1).length();
        check(leftStick && rose > 0.05f && !c.touchLeft && drive->current().cruise == cruise0 && drift < 1e-3f,
              QStringLiteral("stick sinistro in su di 50 punti (asse %1): la camera sale di %2 lungo il suo alto, "
                             "la crociera resta %3; lasciato il dito si ferma (poi %4)")
                  .arg(double(leftY)).arg(double(rose)).arg(double(drive->current().cruise)).arg(double(drift)));
    }

    // Virando col pollice storto (di lato e un po' in su) la crociera resta:
    // era lo sporco dello schema di prima, dove su e giu' era la velocita'.
    {
        const float cruise0 = drive->current().cruise;
        const QVector3D front0 = -gl->cameraPlacement().column(2).toVector3D().normalized();
        touch(QEvent::TouchBegin, { { 1, QEventPoint::Pressed, left } });
        touch(QEvent::TouchUpdate, { { 1, QEventPoint::Updated, left + QPointF(50.0, -15.0) } });
        fly(60);
        touch(QEvent::TouchEnd, { { 1, QEventPoint::Released, left + QPointF(50.0, -15.0) } });
        const QVector3D front1 = -gl->cameraPlacement().column(2).toVector3D().normalized();
        const float turned = qRadiansToDegrees(std::acos(std::clamp(QVector3D::dotProduct(front0, front1), -1.0f, 1.0f)));
        check(turned > 3.0f && drive->current().cruise == cruise0,
              QStringLiteral("virata col pollice storto (50 punti di lato, 15 in su): la camera gira di %1 gradi, la "
                             "crociera resta %2").arg(double(turned)).arg(double(drive->current().cruise)));
    }

    // I tastini + e -: tenuti, la crociera sale e scende come con W e S, e
    // resta quando si lasciano.
    {
        const QPointF plus = CameraDrive::touchButtonRect(CameraDrive::TouchSpeedUp, gl->size()).center();
        const QPointF minus = CameraDrive::touchButtonRect(CameraDrive::TouchSpeedDown, gl->size()).center();
        const float cruise0 = drive->current().cruise;
        touch(QEvent::TouchBegin, { { 5, QEventPoint::Pressed, plus } });
        const bool heldUp = c.throttleUp && !c.touchLeft && !c.touchRight;
        fly(60);
        touch(QEvent::TouchEnd, { { 5, QEventPoint::Released, plus } });
        const float cruise1 = drive->current().cruise;
        fly(30);
        const float kept = drive->current().cruise;
        touch(QEvent::TouchBegin, { { 6, QEventPoint::Pressed, minus } });
        const bool heldDown = c.throttleDown;
        fly(30);
        touch(QEvent::TouchEnd, { { 6, QEventPoint::Released, minus } });
        const float cruise2 = drive->current().cruise;
        check(heldUp && heldDown && !c.throttleUp && !c.throttleDown && cruise1 > cruise0 + 0.2f && kept == cruise1
                  && cruise2 < cruise1 - 0.1f && cruise2 > 0.0f,
              QStringLiteral("tastini + e -: tenuto il + la crociera sale (%1 -> %2) e resta lasciato (%3); il - la "
                             "abbassa (%4)")
                  .arg(double(cruise0)).arg(double(cruise1)).arg(double(kept)).arg(double(cruise2)));
    }

    // I due pollici insieme: il destro verso destra rolla, il sinistro resta suo.
    const QPointF right(gl->width() * 0.6, gl->height() * 0.5);
    const QVector3D up0 = camUp();
    touch(QEvent::TouchBegin, { { 1, QEventPoint::Pressed, left } });
    touch(QEvent::TouchUpdate, { { 1, QEventPoint::Stationary, left }, { 2, QEventPoint::Pressed, right } });
    touch(QEvent::TouchUpdate, { { 1, QEventPoint::Stationary, left },
                                 { 2, QEventPoint::Updated, right + QPointF(50.0, 0.0) } });
    const bool both = c.touchLeft && c.touchRight && c.touchRightOrigin == right
                      && std::abs(c.touchRightX - kAxis) < 1e-3f && c.touchLeftX == 0.0f;
    fly(60);
    const float rolled = qRadiansToDegrees(std::acos(std::clamp(QVector3D::dotProduct(camUp(), up0), -1.0f, 1.0f)));
    touch(QEvent::TouchEnd, { { 1, QEventPoint::Released, left }, { 2, QEventPoint::Released, right } });
    check(both && rolled > 3.0f && !c.touchLeft && !c.touchRight,
          QStringLiteral("due pollici: lo stick destro a destra rolla la camera di %1 gradi in un secondo, il "
                         "sinistro resta suo; alzate le dita, niente resta premuto").arg(double(rolled)));

    // Il doppio tocco frena.
    {
        const QPointF at(gl->width() * 0.3, gl->height() * 0.4);
        const float moving = drive->current().cruise;   // dai tastini +/-
        touch(QEvent::TouchBegin, { { 3, QEventPoint::Pressed, at } });
        touch(QEvent::TouchEnd, { { 3, QEventPoint::Released, at } });
        touch(QEvent::TouchBegin, { { 4, QEventPoint::Pressed, at + QPointF(5.0, 5.0) } });
        const bool tapped = c.brakeTap;
        fly(1);
        touch(QEvent::TouchEnd, { { 4, QEventPoint::Released, at + QPointF(5.0, 5.0) } });
        check(moving > 0.1f && tapped && !c.brakeTap && drive->current().cruise == 0.0f,
              QStringLiteral("doppio tocco: la crociera a zero (era %1), e il comando si consuma (crociera %2)")
                  .arg(double(moving)).arg(double(drive->current().cruise)));
    }


    // Il tastino in cima: un tocco spegne gli urti, uno li riaccende. E' un
    // interruttore: non tiene nulla, non e' uno stick, due tocchi non frenano.
    {
        fly(90);
        const QPointF button = CameraDrive::touchButtonRect(CameraDrive::TouchCollisions, gl->size()).center();
        const bool before = c.collisions;
        const float cruise0 = drive->current().cruise;
        touch(QEvent::TouchBegin, { { 6, QEventPoint::Pressed, button } });
        const bool offWhilePressed = !c.collisions;
        const bool noStick = !c.touchLeft && !c.touchRight && !c.any();
        touch(QEvent::TouchEnd, { { 6, QEventPoint::Released, button } });
        fly(1);
        const bool off = !c.collisions;
        const bool hudOff = m_mw->m_driveHud->text().contains(QLatin1String("collisions off"));
        // I tastini su un fondo scuro, come sulla scena (le immagini restano nel report).
        const auto columnShot = [&]() {
            const qreal dpr = overlay->devicePixelRatioF();
            QImage img((overlay->size() * dpr), QImage::Format_ARGB32_Premultiplied);
            img.setDevicePixelRatio(dpr);
            img.fill(QColor(40, 48, 60));
            overlay->render(&img);
            return img;
        };
        const QImage shot = columnShot();
        touch(QEvent::TouchBegin, { { 7, QEventPoint::Pressed, button + QPointF(3.0, 3.0) } });
        touch(QEvent::TouchEnd, { { 7, QEventPoint::Released, button + QPointF(3.0, 3.0) } });
        fly(1);
        const bool onAgain = c.collisions;
        const QImage shotOn = columnShot();
        // La sbarra (rossa) si vede solo a urti spenti.
        const auto reddish = [&](const QImage &img) {
            const QRectF r = CameraDrive::touchButtonRect(CameraDrive::TouchCollisions, gl->size());
            const qreal dpr = img.devicePixelRatio();
            int n = 0;
            for (int y = int(r.top() * dpr); y < int(r.bottom() * dpr); ++y)
                for (int x = int(r.left() * dpr); x < int(r.right() * dpr); ++x) {
                    const QColor px = img.pixelColor(x, y);
                    if (px.red() > 200 && px.green() < 160 && px.blue() < 140) ++n;
                }
            return n;
        };
        const int redOff = reddish(shot), redOn = reddish(shotOn);
        check(before && offWhilePressed && noStick && off && hudOff && onAgain && !c.brakeTap
                  && drive->current().cruise == cruise0 && redOff > 20 && redOn == 0,
              QStringLiteral("tastino degli urti: un tocco li spegne (indicatore \"collisions off\", tastino sbarrato: "
                             "%1 pixel rossi), un altro li riaccende (%2); niente stick, niente freno")
                  .arg(redOff).arg(redOn));
        shot.save(m_outDir + QStringLiteral("/drive_touch_collisions_off.png"));
        shotOn.save(m_outDir + QStringLiteral("/drive_touch_collisions_on.png"));

        // Senza compute shader il tastino resta sbarrato anche a urti accesi, e
        // la legenda non lo offre; tornati gli shader, di nuovo pulito.
        gl->m_driveNoCompute = true;
        fly(1);
        overlay->update();
        const QImage shotNone = columnShot();
        const QString hudNone = m_mw->m_driveHud->text();
        gl->m_driveNoCompute = false;
        fly(1);
        overlay->update();
        const QImage shotBack = columnShot();
        const int redNone = reddish(shotNone), redBack = reddish(shotBack);
        check(c.collisions && redNone > 20 && redBack == 0
                  && hudNone.contains(QLatin1String("collisions unavailable on this device"))
                  && !hudNone.contains(QLatin1String("inertia, collisions"))
                  && !m_mw->m_driveHud->text().contains(QLatin1String("unavailable")),
              QStringLiteral("senza compute shader il tastino degli urti e' sbarrato anche a urti accesi (%1 pixel "
                             "rossi, poi %2), l'indicatore dice \"collisions unavailable on this device\" e la "
                             "legenda non offre il tastino")
                  .arg(redNone).arg(redBack));
        shotNone.save(m_outDir + QStringLiteral("/drive_touch_collisions_unavailable.png"));
    }

    // La colonna sta anche in una vista bassa (un iPhone in orizzontale): i
    // tastini si rimpiccioliscono, e in una vista alta restano di 52 punti.
    {
        const QSizeF lowView(700.0, 300.0), tallView(1000.0, 800.0);
        const QRectF last = CameraDrive::touchButtonRect(CameraDrive::TouchButtonCount - 1, lowView);
        const QRectF first = CameraDrive::touchButtonRect(0, lowView);
        const QRectF tall = CameraDrive::touchButtonRect(0, tallView);
        check(first.top() >= 14.0 && last.bottom() <= lowView.height() - 14.0 + 1e-6 && first.width() >= 36.0
                  && tall.width() == 52.0,
              QStringLiteral("tastini in una vista alta 300: dal punto %1 al %2, larghi %3 (in una alta 800: %4)")
                  .arg(first.top()).arg(last.bottom()).arg(first.width()).arg(tall.width()));
    }

    m_mw->stopDrive();
    check(!overlay->isVisible() && gl->driveTouchButtons() == 0,
          QStringLiteral("guida spenta: stick e tastini spariscono, e il tocco torna alla scena"));
    // Nel 4D l'ambiente va verso W: anche i tastini W+ e W-.
    if (buildDriveScene(QStringLiteral("surfaces/Parametric/Surfaces/Equations/S3/Clifford's Torus.json"))) {
        m_mw->m_btnDrive->click();
        const int buttons = gl->driveTouchButtons();
        m_mw->stopDrive();
        check(buttons == CameraDrive::TouchButtonCount,
              QStringLiteral("DRIVE a tocco nel 4D: sei tastini (urti, inerzia, +, -, W+, W-), l'ambiente va verso W (%1)")
                  .arg(buttons));
    }
    m_mw->m_driveTouchUiForced = false;
}

// L'INERZIA ACCESA E SPENTA (DriveControls::inertia, 2026-12-29). Accesa,
// lasciato l'acceleratore la crociera resta; spenta, il veicolo si arresta in
// fretta: con W, S, la rotella, il tastino + e il grilletto, dal vivo, nel
// passo del REC e col cursore oltre la fine del volo; il volo registrato rifa'
// l'arresto. La accendono e spengono V, la croce del pad e il tastino a tocco.
void ScenarioTest::runDriveInertiaScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    CameraDrive *drive = m_mw->m_drive;
    DriveControls &c = drive->controls();
    const float dt = 1.0f / 60.0f;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Guida libera: l'inerzia accesa e spenta =="));
    auto fly = [&](int frames) { for (int i = 0; i < frames; ++i) drive->advance(dt); };
    auto camPos = [&]() { return gl->cameraPlacement().column(3).toVector3D(); };
    auto tapKey = [&](int key) {
        QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier), up(QEvent::KeyRelease, key, Qt::NoModifier);
        QCoreApplication::sendEvent(gl, &down);
        QCoreApplication::sendEvent(gl, &up);
    };
    auto touch = [&](QEvent::Type type, QEventPoint::State state, const QPointF &at) {
        QEventPoint pt(9, state, at, gl->mapToGlobal(at));
        QMutableEventPoint::setPosition(pt, at);
        QTouchEvent e(type, nullptr, Qt::NoModifier, { pt });
        QCoreApplication::sendEvent(gl, &e);
    };
    auto hudSays = [&](const char *text) { return m_mw->m_driveHud && m_mw->m_driveHud->text().contains(QLatin1String(text)); };
    // Quanta strada fa la camera nei `frames` passi, e se alla fine e' ferma.
    auto drift = [&](int frames) {
        const QVector3D p = camPos();
        fly(frames);
        return (camPos() - p).length();
    };

    if (!buildDriveScene(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) return;
    m_mw->m_driveTouchUiForced = true;
    const bool collisions0 = c.collisions;
    c.collisions = false;
    auto restore = qScopeGuard([&] {
        c.inertia = true;
        c.collisions = collisions0;
        m_mw->m_driveTouchUiForced = false;
        if (m_mw->m_gamepad) m_mw->m_gamepad->setTestState(std::nullopt);
        m_mw->stopDrive();
    });
    c.inertia = true;
    m_mw->m_btnDrive->click();

    // ACCESA, come sempre: lasciato S (davanti c'e' il toro) la crociera resta.
    c.throttleDown = true;
    fly(60);
    c.throttleDown = false;
    const float cruise = drive->current().cruise;
    fly(120);
    const float kept = drift(60);
    check(cruise < -0.3f && drive->current().cruise == cruise && kept > 0.3f && !hudSays("inertia off"),
          QStringLiteral("inerzia accesa: lasciato S la crociera resta %1, la camera va avanti (%2 in un secondo)")
              .arg(double(cruise)).arg(double(kept)));

    // V in corsa, senza acceleratore: si arresta.
    tapKey(Qt::Key_V);
    const bool off = !c.inertia && !c.any();
    fly(1);
    const bool hudOff = hudSays("inertia off");
    const float slide = drift(90);
    const float still = drift(60);
    check(off && hudOff && drive->current().cruise == 0.0f && slide < 0.2f && still < 1e-3f,
          QStringLiteral("V in corsa: inerzia spenta (indicatore \"inertia off\": %1), la camera si arresta in %2 e "
                         "resta ferma (%3)").arg(hudOff ? 1 : 0).arg(double(slide)).arg(double(still)));

    // SPENTA: tenuto S va come prima, lasciato si arresta. La virata non lo tiene in moto.
    const float tStart = gl->sceneTime();
    c.throttleDown = true;
    fly(60);
    const float same = drive->current().cruise;
    const float tRelease = gl->sceneTime();
    c.throttleDown = false;
    c.yawLeft = true;
    fly(60);
    c.yawLeft = false;
    const float speed = drive->current().speed;
    fly(60);
    const float rest = drift(60);
    const QVector3D stopped = camPos();
    check(std::abs(same - cruise) < 1e-3f && std::abs(speed) < 0.01f && rest < 1e-3f,
          QStringLiteral("inerzia spenta: tenuto S la crociera e' quella di prima (%1), lasciato la camera si arresta "
                         "anche virando (velocita' %2 dopo un secondo, poi %3 di strada)")
              .arg(double(same)).arg(double(speed)).arg(double(rest)));

    // Il volo registrato rifa' l'arresto, anche riaccesa l'inerzia; e il
    // cursore oltre la fine lascia la camera ferma.
    {
        const float tEnd = gl->sceneTime();
        tapKey(Qt::Key_V);
        const bool onAgain = c.inertia;
        m_mw->seekSceneTime(tRelease + 0.1f);
        const QVector3D moving = camPos();
        m_mw->seekSceneTime(tEnd);
        const float replayErr = (camPos() - stopped).length();
        tapKey(Qt::Key_V);
        m_mw->seekSceneTime(tEnd + 2.0f);
        const float beyond = (camPos() - stopped).length();
        check(onAgain && (moving - stopped).length() > 0.01f && replayErr < 1e-3f && beyond < 1e-3f && tStart < tRelease,
              QStringLiteral("il cursore T rifa' l'arresto (scarto %1), e due secondi oltre la fine la camera e' ancora li' "
                             "(%2)").arg(double(replayErr)).arg(double(beyond)));
    }

    // Il cursore oltre la fine di un volo lasciato in corsa: nessuno tiene
    // l'acceleratore, la camera si arresta; con l'inerzia prosegue.
    {
        float way[2] = { 0.0f, 0.0f };
        for (const bool inertia : { false, true }) {
            c.inertia = inertia;
            c.throttleDown = true;
            fly(60);
            c.throttleDown = false;
            const QVector3D p = camPos();
            m_mw->seekSceneTime(gl->sceneTime() + 2.0f);
            way[inertia ? 1 : 0] = (camPos() - p).length();
        }
        c.inertia = false;
        fly(90);
        check(way[0] < 0.2f && way[1] > 0.5f,
              QStringLiteral("cursore due secondi oltre un volo in corsa: %1 di strada senza inerzia, %2 con l'inerzia")
                  .arg(double(way[0])).arg(double(way[1])));
    }

    // Il passo del REC a 30 fps: lo stesso arresto.
    {
        c.throttleDown = true;
        for (int i = 0; i < 30; ++i) m_mw->advanceSceneBy(1.0f / 30.0f, false);
        const float held = drive->current().speed;
        c.throttleDown = false;
        for (int i = 0; i < 45; ++i) m_mw->advanceSceneBy(1.0f / 30.0f, false);
        check(held < -0.1f && std::abs(drive->current().speed) < 0.01f,
              QStringLiteral("passo del REC: tenuto S va (%1), lasciato si arresta (%2)")
                  .arg(double(held)).arg(double(drive->current().speed)));
    }

    // La rotella: girando va, ferma da un po' si arresta.
    {
        float turning = 0.0f;
        for (int i = 0; i < 8; ++i) {
            c.wheelSteps = -1.0f;
            fly(6);
            turning = drive->current().cruise;
        }
        fly(90);
        check(turning < -0.3f && drive->current().cruise == 0.0f && std::abs(drive->current().speed) < 0.01f,
              QStringLiteral("rotella: otto scatti danno la crociera %1, poi ferma si arresta (%2)")
                  .arg(double(turning)).arg(double(drive->current().speed)));
    }

    // Il tocco: il + tenuto e lasciato; il tastino dell'inerzia, accanto agli urti.
    {
        const QPointF minus = CameraDrive::touchButtonRect(CameraDrive::TouchSpeedDown, gl->size()).center();
        touch(QEvent::TouchBegin, QEventPoint::Pressed, minus);
        fly(60);
        const float held = drive->current().speed;
        touch(QEvent::TouchEnd, QEventPoint::Released, minus);
        fly(90);
        const float left = drive->current().speed;
        const QRectF rect = CameraDrive::touchButtonRect(CameraDrive::TouchInertia, gl->size());
        const QRectF collide = CameraDrive::touchButtonRect(CameraDrive::TouchCollisions, gl->size());
        const auto shot = [&](const QString &name) {
            QWidget *overlay = gl->findChild<QWidget *>(QStringLiteral("driveTouchOverlay"));
            if (!overlay) return;
            const qreal dpr = overlay->devicePixelRatioF();
            QImage img(overlay->size() * dpr, QImage::Format_ARGB32_Premultiplied);
            img.setDevicePixelRatio(dpr);
            img.fill(QColor(40, 48, 60));
            overlay->render(&img);
            img.save(m_outDir + name);
        };
        shot(QStringLiteral("/drive_touch_inertia_off.png"));
        touch(QEvent::TouchBegin, QEventPoint::Pressed, rect.center());
        const bool on = c.inertia && !c.any() && c.collisions == false;
        touch(QEvent::TouchEnd, QEventPoint::Released, rect.center());
        shot(QStringLiteral("/drive_touch_inertia_on.png"));
        touch(QEvent::TouchBegin, QEventPoint::Pressed, rect.center());
        touch(QEvent::TouchEnd, QEventPoint::Released, rect.center());
        check(held < -0.1f && std::abs(left) < 0.01f && on && !c.inertia && rect.top() == collide.top()
                  && rect.right() < collide.left(),
              QStringLiteral("a tocco: il - tenuto va (%1), lasciato si arresta (%2); il tastino accanto agli urti accende "
                             "e spegne l'inerzia").arg(double(held)).arg(double(left)));
    }

    // Il pad: il grilletto, e la croce di lato.
    if (Gamepad *pad = m_mw->m_gamepad) {
        GamepadState s;
        s.connected = true;
        s.name = QStringLiteral("Test pad");
        const GamepadState idle = s;
        s.leftTrigger = 1.0f;
        pad->setTestState(s);
        for (int i = 0; i < 60; ++i) { pad->step(dt); fly(1); }
        const float held = drive->current().speed;
        // Lasciato il grilletto, con uno stick ancora in uso: si arresta lo stesso.
        s.leftTrigger = 0.0f;
        s.leftStick = QPointF(1.0, 0.0);
        pad->setTestState(s);
        for (int i = 0; i < 90; ++i) { pad->step(dt); fly(1); }
        const float left = drive->current().speed;
        pad->setTestState(idle);
        pad->step(dt);
        m_mw->handleDrivePadButton(GamepadButton::Left);
        const bool on = c.inertia;
        m_mw->handleDrivePadButton(GamepadButton::Right);
        check(held < -0.1f && std::abs(left) < 0.01f && on && !c.inertia,
              QStringLiteral("pad: L2 tenuto va (%1), lasciato si arresta anche virando (%2); la croce di lato accende e "
                             "spegne l'inerzia").arg(double(held)).arg(double(left)));
        pad->setTestState(std::nullopt);
    }

    // Spenta e riaccesa la guida, la scelta resta (e fra le sessioni: QSettings).
    m_mw->stopDrive();
    const bool saved = !QSettings().value(QStringLiteral("drive/inertia"), true).toBool();
    m_mw->m_btnDrive->click();
    check(saved && !c.inertia && m_mw->driveRunning(),
          QStringLiteral("DRIVE spento e riacceso: l'inerzia resta spenta, e la preferenza e' salvata (%1)").arg(saved ? 1 : 0));
}

// IL VOLO NEL FILE: Save di un record e di una scena H3 col volo, e di nuovo
// aperti. Il volo riparte da solo, la scena e' pulita, il cursore rifa' le
// pose del volo dal vivo (entro la tolleranza dello sfoltimento), e un volo
// riaperto e non toccato si riscrive identico.
void ScenarioTest::runDriveFlightFileScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    const QString kTorus = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json");
    const QString kSphere = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json");
    CameraDrive *drive = m_mw->m_drive;
    DriveControls &c = drive->controls();
    const float dt = 1.0f / 60.0f;
    auto camPos = [&]() { return gl->cameraPlacement().column(3).toVector3D(); };
    auto camFront = [&]() { return -gl->cameraPlacement().column(2).toVector3D().normalized(); };
    auto text = [](const QJsonObject &o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); };
    auto writeJson = [&](const QString &path, const QJsonObject &o) {
        QFile f(path);
        return f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(o).toJson()) > 0;
    };

    // --- UNA SCENA 3D (la guida vola solo nelle scene, 2026-12-04) --------------
    if (!buildDriveScene(kTorus)) return;
    m_mw->selectSceneObject(0);
    m_mw->m_btnDrive->click();
    struct Shot { float t; QVector3D pos, front; Space4::Matrix curved; };
    std::vector<Shot> shots;
    auto flyShooting = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            drive->advance(dt);
            if (i % 20 == 19) shots.push_back({ gl->sceneTime(), camPos(), camFront(), gl->curvedCamera() });
        }
    };
    c.throttleUp = c.yawLeft = true;
    flyShooting(240);
    c.throttleUp = c.yawLeft = false;
    c.pitchUp = c.rollRight = true;
    flyShooting(120);
    c.pitchUp = c.rollRight = false;
    flyShooting(60);
    // Salvata con DRIVE ACCESA: riaperta, il volo riparte da solo.
    const int samples = int(drive->track().size());
    PresetSerializer::MotionRunState run;
    const QJsonObject sceneR3 = m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Drive 3D"), run, false);
    const QJsonObject envR3 = sceneR3.value(QStringLiteral("environment")).toObject();
    const QJsonObject flight = envR3.value(QStringLiteral("driveFlight")).toObject();
    const int poses = flight.value(QStringLiteral("poses")).toArray().size();
    const QString r3Path = m_outDir + QStringLiteral("/drive-flight-3d-scene.json");
    check(envR3.value(QStringLiteral("activeMotion")).toString() == QLatin1String("drive")
              && flight.value(QStringLiteral("space")).toString() == QLatin1String("R3") && poses > 1
              && poses < samples / 2 && writeJson(r3Path, sceneR3),
          QStringLiteral("Save della scena 3D: moto \"drive\", il volo sfoltito nel record dell'ambiente (%1 pose per "
                         "%2 campioni, %3 byte)")
              .arg(poses).arg(samples).arg(text(flight).size()));
    // Di nuovo aperta, dopo un preset.
    if (!loadSurface(kSphere)) return;
    m_discardOnPrompt = true;
    const bool r3Loaded = m_mw->loadSceneFile(r3Path);
    m_discardOnPrompt = false;
    const bool replaying = r3Loaded && m_mw->driveRunning() && m_mw->driveOwnsCamera() && gl->objectCount() == 2;
    const bool cleanAtLoad = !m_mw->hasUnsavedWork();
    wait(300);   // il volo riparte da solo
    const bool cleanAfter = !m_mw->hasUnsavedWork();
    float err = 0.0f;
    for (const Shot &s : shots) {
        m_mw->seekSceneTime(s.t);
        err = std::max({ err, (camPos() - s.pos).length(), (camFront() - s.front).length() });
    }
    check(replaying && cleanAtLoad && cleanAfter && err < 2e-3f,
          QStringLiteral("scena 3D riaperta: la guida rifa' il volo da sola (%1), scena pulita (%2, %3), il cursore "
                         "ritrova le pose del volo dal vivo (scarto massimo %4)")
              .arg(replaying).arg(cleanAtLoad).arg(cleanAfter).arg(double(err)));
    const QJsonObject again = m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Drive 3D"), run, false)
                                  .value(QStringLiteral("environment")).toObject()
                                  .value(QStringLiteral("driveFlight")).toObject();
    check(text(again) == text(flight), QStringLiteral("Save della scena 3D riaperta e non toccata: lo stesso volo del file"));
    m_mw->stopDrive();

    // --- SALVATA CON DRIVE SPENTA (segnalato dall'utente, 2026-12-12) ----------
    // Riaperta: spenta, con la vista che si vedeva, anche se la camera l'ha
    // spostata l'utente dopo il volo; il cursore T ritrova il volo. Prima il
    // volo ripartiva da solo dal suo inizio.
    const auto saveAndReopen = [&](const QString &file) {
        const QString path = m_outDir + QLatin1Char('/') + file;
        const bool written = writeJson(path, m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Drive off"), run, false));
        if (!loadSurface(kSphere)) return false;
        m_discardOnPrompt = true;
        const bool ok = written && m_mw->loadSceneFile(path);
        m_discardOnPrompt = false;
        wait(300);
        return ok;
    };
    for (const bool moved : { false, true }) {
        if (!buildDriveScene(kTorus)) return;
        m_mw->selectSceneObject(0);
        m_mw->m_btnDrive->click();
        shots.clear();
        c.throttleUp = c.yawLeft = true;
        flyShooting(150);
        c.throttleUp = c.yawLeft = false;
        m_mw->m_btnDrive->click();
        const float savedT = gl->sceneTime();
        if (moved) {
            gl->setCameraPos(QVector3D(0.0f, 0.0f, 40.0f));
            gl->setCameraYaw(0.0f);
            gl->setCameraPitch(0.0f);
            gl->setCameraRoll(0.0f);
        }
        const QVector3D p = camPos(), f = camFront();
        const QByteArray before = text(drive->toJson());
        const bool ok = saveAndReopen(QStringLiteral("drive-off-%1.json").arg(moved ? 1 : 0));
        const float posErr = (camPos() - p).length(), frontErr = (camFront() - f).length();
        const bool off = ok && !m_mw->driveRunning() && m_mw->driveOwnsCamera() && m_mw->m_btnStart->text() == QLatin1String("START");
        const bool clean = !m_mw->hasUnsavedWork();
        const float tErr = std::abs(gl->sceneTime() - savedT);
        const bool same = text(drive->toJson()) == before;
        float flightErr = 0.0f;
        for (const Shot &s : shots) {
            if (s.t > savedT - 0.05f) continue;
            m_mw->seekSceneTime(s.t);
            flightErr = std::max({ flightErr, (camPos() - s.pos).length(), (camFront() - s.front).length() });
        }
        check(off && clean && same && posErr < 1e-3f && frontErr < 1e-3f && tErr < 1e-3f && flightErr < 2e-3f,
              QStringLiteral("scena salvata con DRIVE spenta%1: riaperta spenta, master su START (%2), pulita (%3), la "
                             "vista salvata (scarto %4, %5), T com'era (%6); il cursore ritrova il volo (%7); lo stesso "
                             "volo al Save dopo (%8)")
                  .arg(moved ? QStringLiteral(" e la camera spostata") : QString())
                  .arg(off).arg(clean).arg(posErr).arg(frontErr).arg(tErr).arg(flightErr).arg(same));
    }
    // Il RESET e poi la camera spostata: del volo non resta niente, il file non
    // lo porta, e la vista e' quella salvata.
    {
        if (!buildDriveScene(kTorus)) return;
        m_mw->selectSceneObject(0);
        m_mw->m_btnDrive->click();
        c.throttleUp = true;
        flyShooting(90);
        c.throttleUp = false;
        m_mw->m_btnDrive->click();
        m_mw->seekSceneTime(0.0f);
        gl->setCameraPos(QVector3D(3.0f, 0.0f, 20.0f));
        const QVector3D p = camPos();
        const bool ok = saveAndReopen(QStringLiteral("drive-off-start.json"));
        check(ok && !m_mw->driveRunning() && !m_mw->driveOwnsCamera() && (camPos() - p).length() < 1e-3f,
              QStringLiteral("DRIVE spenta, T a 0 e la camera spostata: nessun volo nel file, la vista salvata (scarto %1)")
                  .arg((camPos() - p).length()));
    }

    // --- UN RECORD COL VOLO (di quando la guida volava con una superficie sola) ---
    // Il volo non si rifa': niente guida, il tasto resta spento.
    {
        if (!loadSurface(kTorus)) return;
        QJsonObject rec = m_mw->m_presetSerializer->buildMotionJson(QStringLiteral("Drive Flight"), run, false);
        rec[QStringLiteral("driveFlight")] = flight;
        rec[QStringLiteral("activeMotion")] = QStringLiteral("drive");
        const QString recPath = m_outDir + QStringLiteral("/drive-flight-record.json");
        const bool written = writeJson(recPath, rec);
        if (!loadSurface(kSphere)) return;
        LibraryManager lm;
        const LibraryItem item = lm.parseJson(recPath, LibraryType::Motion);
        m_mw->applyMotionExample(item);
        wait(300);
        check(written && !item.driveFlight.isEmpty() && !m_mw->driveRunning() && !m_mw->driveOwnsCamera()
                  && !m_mw->m_btnDrive->isEnabled(),
              QStringLiteral("un record col volo: il volo non si rifa', niente guida (accesa %1, volo %2), tasto spento")
                  .arg(m_mw->driveRunning() ? 1 : 0).arg(m_mw->driveOwnsCamera() ? 1 : 0));
    }

    // --- UNA SCENA H3 ------------------------------------------------------------
    pressNew();
    m_discardOnPrompt = true;
    m_mw->startScene(MainWindow::SceneSpace::SpaceH3);
    wait(300);
    m_discardOnPrompt = false;
    m_mw->addShapeToScene(shapePath(kSphere));
    wait(500);
    if (!gl->hyperbolicSpace() || gl->objectCount() != 2) {
        check(false, QStringLiteral("scena H3 con la sfera: non parte"));
        return;
    }
    m_mw->selectSceneObject(0);
    m_mw->m_btnDrive->click();
    shots.clear();
    c.throttleUp = c.yawRight = true;
    flyShooting(200);
    c.throttleUp = c.yawRight = false;
    c.pitchDown = true;
    flyShooting(100);
    c.pitchDown = false;
    const QJsonObject sceneJson = m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Drive H3"), run, false);
    const QJsonObject sceneFlight = sceneJson.value(QStringLiteral("environment")).toObject()
                                        .value(QStringLiteral("driveFlight")).toObject();
    const QString scenePath = m_outDir + QStringLiteral("/drive-flight-h3-scene.json");
    check(sceneFlight.value(QStringLiteral("space")).toString() == QLatin1String("H3") && writeJson(scenePath, sceneJson),
          QStringLiteral("Save della scena H3: il volo nel record dell'ambiente, nello spazio H3 (%1 pose)")
              .arg(sceneFlight.value(QStringLiteral("poses")).toArray().size()));
    pressNew();
    m_discardOnPrompt = true;
    const bool loaded = m_mw->loadSceneFile(scenePath);
    m_discardOnPrompt = false;
    wait(300);
    const bool sceneReplaying = loaded && gl->hyperbolicSpace() && gl->objectCount() == 2 && m_mw->driveRunning();
    double h3Err = 0.0;
    for (const Shot &s : shots) {
        m_mw->seekSceneTime(s.t);
        const Space4::Matrix &now = gl->curvedCamera();
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) h3Err = std::max(h3Err, std::abs(now.m[i][j] - s.curved.m[i][j]));
    }
    check(sceneReplaying && h3Err < 2e-3,
          QStringLiteral("scena H3 riaperta: la guida rifa' il volo (%1), il cursore ritrova le camere del volo dal "
                         "vivo (scarto massimo %2)").arg(sceneReplaying).arg(h3Err));
    m_mw->stopDrive();

    // --- UNA SCENA S3 ------------------------------------------------------------
    // Un volo lungo, oltre l'antipodo del centro (la posizione nel file e' il
    // logaritmo nel centro: li' cambia verso), con virate e beccheggio.
    pressNew();
    m_discardOnPrompt = true;
    m_mw->startScene(MainWindow::SceneSpace::SpaceS3);
    wait(300);
    m_discardOnPrompt = false;
    m_mw->addShapeToScene(shapePath(kSphere));
    wait(500);
    if (!gl->sphericalSpace() || gl->objectCount() != 2) {
        check(false, QStringLiteral("scena S3 con la sfera: non parte"));
        return;
    }
    // Lontano dalla sfera: il volo non la tocca.
    gl->setObjectPosition(QVector3D(0.0f, 3.0f, 0.0f));
    gl->setObjectScale(0.3f);
    m_mw->selectSceneObject(0);
    m_mw->m_btnDrive->click();
    shots.clear();
    double s3Farthest = 0.0;
    c.throttleUp = c.boost = true;
    for (int k = 0; k < 30; ++k) {
        flyShooting(20);
        s3Farthest = std::max(s3Farthest, S3::distance(S3::origin(), gl->curvedCamera() * S3::origin()));
    }
    c.boost = false;
    c.yawRight = true;
    flyShooting(120);
    c.yawRight = c.throttleUp = false;
    c.pitchUp = true;
    flyShooting(100);
    c.pitchUp = false;
    const QJsonObject s3Json = m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Drive S3"), run, false);
    const QJsonObject s3Flight = s3Json.value(QStringLiteral("environment")).toObject()
                                     .value(QStringLiteral("driveFlight")).toObject();
    const QString s3Path = m_outDir + QStringLiteral("/drive-flight-s3-scene.json");
    check(s3Flight.value(QStringLiteral("space")).toString() == QLatin1String("S3") && s3Farthest > M_PI - 0.1
              && writeJson(s3Path, s3Json),
          QStringLiteral("Save della scena S3: il volo nel record dell'ambiente, nello spazio S3 (%1 pose; il volo "
                         "passa a %2 raggi dal centro)")
              .arg(s3Flight.value(QStringLiteral("poses")).toArray().size()).arg(s3Farthest));
    pressNew();
    m_discardOnPrompt = true;
    const bool s3Loaded = m_mw->loadSceneFile(s3Path);
    m_discardOnPrompt = false;
    wait(300);
    const bool s3Replaying = s3Loaded && gl->sphericalSpace() && gl->objectCount() == 2 && m_mw->driveRunning();
    double s3Err = 0.0;
    for (const Shot &s : shots) {
        m_mw->seekSceneTime(s.t);
        const Space4::Matrix &now = gl->curvedCamera();
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) s3Err = std::max(s3Err, std::abs(now.m[i][j] - s.curved.m[i][j]));
    }
    check(s3Replaying && s3Err < 2e-3,
          QStringLiteral("scena S3 riaperta: la guida rifa' il volo (%1), il cursore ritrova le camere del volo dal "
                         "vivo (scarto massimo %2)").arg(s3Replaying).arg(s3Err));
    const QJsonObject s3Again = m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Drive S3"), run, false)
                                    .value(QStringLiteral("environment")).toObject()
                                    .value(QStringLiteral("driveFlight")).toObject();
    check(text(s3Again) == text(s3Flight), QStringLiteral("Save della scena S3 riaperta e non toccata: lo stesso volo del file"));
    // Un volo di S3 non e' di H3: in una scena H3 non si carica.
    m_mw->stopDrive();
    pressNew();
    m_discardOnPrompt = true;
    m_mw->startScene(MainWindow::SceneSpace::SpaceH3);
    wait(300);
    m_discardOnPrompt = false;
    m_mw->releaseDriveCamera();
    const bool refused = gl->hyperbolicSpace() && !drive->loadJson(s3Flight) && !m_mw->driveOwnsCamera();
    check(refused, QStringLiteral("un volo di S3 in una scena H3: rifiutato, nessun volo"));
    m_mw->stopDrive();
    pressNew();
}

// IL PAD IN DRIVE (gamepad.h), con uno stato finto: a ogni passo il pad scrive
// i comandi (InputHandler::handleGamepad) e la guida avanza dal vivo. Come un
// drone: il sinistro su e giu' (come R) e virata, il destro beccheggio e
// rollio, R2 e L2 la crociera (allo stesso ritmo di W); una virata storta non
// tocca la crociera. La deriva non e' un comando (scena pulita, volo registrato
// non interrotto), uno stick vero prende il posto del volo; un pad scollegato
// rilascia i comandi; a guida spenta torna a girare la vista.
void ScenarioTest::runDrivePadScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    CameraDrive *drive = m_mw->m_drive;
    Gamepad *pad = m_mw->m_gamepad;
    if (!pad) {
        check(false, QStringLiteral("il pad esiste (MainWindow::setupGamepad)"));
        return;
    }
    auto restorePad = qScopeGuard([pad] { pad->setTestState(std::nullopt); });
    DriveControls &c = drive->controls();
    const float dt = 1.0f / 60.0f;
    auto fly = [&](int frames) { for (int i = 0; i < frames; ++i) drive->advance(dt); };
    auto camPos = [&]() { return gl->cameraPlacement().column(3).toVector3D(); };
    auto camRight = [&]() { return gl->cameraPlacement().column(0).toVector3D().normalized(); };
    auto camUp = [&]() { return gl->cameraPlacement().column(1).toVector3D().normalized(); };
    auto camFront = [&]() { return -gl->cameraPlacement().column(2).toVector3D().normalized(); };
    auto state = [](const QPointF &left, const QPointF &right, float l2, float r2) {
        GamepadState s;
        s.connected = true;
        s.name = QStringLiteral("Test pad");
        s.leftStick = left;
        s.rightStick = right;
        s.leftTrigger = l2;
        s.rightTrigger = r2;
        return s;
    };
    const GamepadState rest = state(QPointF(), QPointF(), 0.0f, 0.0f);
    // `frames` passi col pad nello stato dato (il pad scrive, la guida
    // avanza), poi il pad a riposo per un passo: i comandi si rilasciano.
    auto flyPad = [&](const GamepadState &s, int frames) {
        pad->setTestState(s);
        for (int i = 0; i < frames; ++i) {
            pad->step(dt);
            drive->advance(dt);
        }
        pad->setTestState(rest);
        pad->step(dt);
    };
    // Ferma il veicolo: freno, poi l'inerzia si spegne.
    auto halt = [&] {
        c.brake = true;
        fly(120);
        c.brake = false;
        fly(120);
    };

    // Un pulsante premuto e lasciato (i fronti fra due passi).
    auto pressButton = [&](GamepadButton b) {
        GamepadState s = rest;
        s.buttons = 1u << int(b);
        pad->setTestState(s);
        pad->step(dt);
        pad->setTestState(rest);
        pad->step(dt);
        wait(150);
    };
    auto withButton = [&](GamepadState s, GamepadButton b) {
        s.buttons |= 1u << int(b);
        return s;
    };

    m_lines.append(QStringLiteral("-- il pad in DRIVE --"));
    if (!buildDriveScene(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) return;
    pressButton(GamepadButton::Triangle);
    if (!m_mw->driveRunning()) {
        check(false, QStringLiteral("pad: \u25B3 non accende DRIVE"));
        return;
    }
    check(true, QStringLiteral("\u25B3 accende DRIVE da fuori, come il tasto"));
    m_mw->markWholeSceneClean();

    // La deriva di uno stick lasciato andare: non e' un comando.
    {
        const QVector3D p0 = camPos(), f0 = camFront();
        pad->setTestState(state(QPointF(0.1, -0.08), QPointF(-0.09, 0.1), 0.04f, 0.03f));
        pad->step(dt);
        const bool idle = !c.pad && !c.any();
        flyPad(state(QPointF(0.1, -0.08), QPointF(-0.09, 0.1), 0.04f, 0.03f), 60);
        check(idle && (camPos() - p0).length() < 1e-6f && (camFront() - f0).length() < 1e-6f
                  && drive->current().cruise == 0.0f && !m_mw->hasUnsavedWork(),
              QStringLiteral("pad a riposo con un po' di deriva (dentro la zona morta): nessun comando, la camera "
                             "resta ferma e la scena pulita"));
    }

    // R2 premuto: la crociera sale allo stesso ritmo di W tenuto.
    {
        // Tutti e due da fermo: T non sta sulla griglia dei passi (la guida e'
        // partita col timer dal vivo) e la crociera letta e' interpolata fra
        // due campioni; da fermo la fase e' la stessa per pad e tasto.
        const float cruise0 = drive->current().cruise;
        flyPad(state(QPointF(), QPointF(), 0.0f, 1.0f), 60);
        const float byPad = drive->current().cruise - cruise0;
        const bool released = !c.pad && c.padThrottle == 0.0f;
        const bool dirty = m_mw->hasUnsavedWork();
        halt();
        const float key0 = drive->current().cruise;
        c.throttleUp = true;
        fly(60);
        c.throttleUp = false;
        const float byKey = drive->current().cruise - key0;
        check(byPad > 0.3f && std::abs(byPad - byKey) < 1e-5f && released && dirty,
              QStringLiteral("R2 tutto premuto per un secondo: la crociera sale di %1, come W tenuto (%2); "
                             "lasciato, si rilascia; la scena e' da salvare").arg(double(byPad)).arg(double(byKey)));
        // L3 tenuto: tutto piu' veloce, come le Maiuscole.
        fly(120);
        const float cruise = drive->current().cruise;
        flyPad(withButton(rest, GamepadButton::L3), 90);
        const float boosted = drive->current().speed;
        // Cross tenuto: il freno, e non e' lo START (la guida se lo tiene).
        const QString start0 = m_mw->m_btnStart->text();
        flyPad(withButton(rest, GamepadButton::Cross), 30);
        check(boosted > cruise * 1.5f && drive->current().cruise == 0.0f && !c.padBrake && !c.padBoost
                  && m_mw->m_btnStart->text() == start0 && m_mw->driveRunning(),
              QStringLiteral("L3 tenuto: la velocita' sale oltre la crociera (%1 -> %2); \u2715 tenuto frena (crociera "
                             "%3) e non preme START").arg(double(cruise)).arg(double(boosted))
                  .arg(double(drive->current().cruise)));
        halt();
        // La croce su e giu': le velocita' per due e a meta', come + e -.
        pressButton(GamepadButton::Up);
        const float doubled = c.speedScale;
        pressButton(GamepadButton::Down);
        pressButton(GamepadButton::Down);
        const float halved = c.speedScale;
        pressButton(GamepadButton::Up);
        check(doubled == 2.0f && halved == 0.5f && c.speedScale == 1.0f,
              QStringLiteral("croce \u2191 \u2193: le velocita' per due (%1) e a meta' (%2), come + e -")
                  .arg(double(doubled)).arg(double(halved)));
        // Il quadrato: gli urti spenti e riaccesi, come il tasto C. In DRIVE non
        // e' il Reset View di fuori: la camera resta dov'e'.
        halt();
        const bool before = c.collisions;
        const QVector3D p0 = camPos();
        pressButton(GamepadButton::Square);
        // L'indicatore mostra i comandi del pad solo con un pad collegato: il
        // pad finto lo e' per questa lettura, col DualSense acceso o spento.
        const bool wasConnected = pad->m_connected;
        pad->m_connected = true;
        fly(1);
        const bool toggled = c.collisions != before;
        const bool hudOff = m_mw->m_driveHud->text().contains(QLatin1String("collisions off"));
        const bool legend = m_mw->m_driveHud->text().contains(QStringLiteral("R2 / L2: speed"))
                            && m_mw->m_driveHud->text().contains(QStringLiteral("\u25a1 collisions"));
        pad->m_connected = wasConnected;
        pressButton(GamepadButton::Square);
        fly(1);
        check(before && toggled && hudOff && legend && c.collisions
                  && !m_mw->m_driveHud->text().contains(QLatin1String("collisions off"))
                  && (camPos() - p0).length() < 1e-4f && m_mw->driveRunning(),
              QStringLiteral("\u25a1: gli urti spenti (indicatore \"collisions off\", legenda del pad %1) e riaccesi, "
                             "come C; la camera non torna all'inquadratura (spostata di %2)")
                  .arg(legend).arg(double((camPos() - p0).length())));
    }

    // Lo stick sinistro a destra vira a destra; il destro in su alza il muso,
    // a destra rolla a destra.
    {
        QVector3D f0 = camFront(), r0 = camRight(), u0 = camUp();
        flyPad(state(QPointF(1.0, 0.0), QPointF(), 0.0f, 0.0f), 30);
        const float yawed = QVector3D::dotProduct(camFront() - f0, r0);
        f0 = camFront(); u0 = camUp();
        flyPad(state(QPointF(), QPointF(0.0, 1.0), 0.0f, 0.0f), 30);
        const float pitched = QVector3D::dotProduct(camFront() - f0, u0);
        u0 = camUp(); r0 = camRight();
        flyPad(state(QPointF(), QPointF(1.0, 0.0), 0.0f, 0.0f), 30);
        const float rolled = QVector3D::dotProduct(camUp() - u0, r0);
        check(yawed > 0.05f && pitched > 0.05f && rolled > 0.05f,
              QStringLiteral("stick sinistro a destra: vira a destra (%1); destro in su: muso in su (%2); destro a "
                             "destra: rolla a destra (%3)").arg(double(yawed)).arg(double(pitched)).arg(double(rolled)));
        halt();
        // La virata storta (lo stick anche un po' in su, come la spinge un
        // pollice): la crociera non cambia; cambiava quando stava sullo stick.
        const float cruise0 = drive->current().cruise;
        flyPad(state(QPointF(1.0, 0.35), QPointF(), 0.0f, 0.0f), 60);
        const float cruise1 = drive->current().cruise;
        check(cruise0 == 0.0f && cruise1 == 0.0f,
              QStringLiteral("virata storta (stick sinistro a destra e un po' in su, un secondo): la crociera resta "
                             "%1 (prima %2)").arg(double(cruise1)).arg(double(cruise0)));
        halt();
    }

    // Lo stick sinistro in su sale lungo l'alto della camera come R tenuto, in giu' scende.
    {
        QVector3D p0 = camPos();
        const QVector3D up = camUp();
        flyPad(state(QPointF(0.0, 1.0), QPointF(), 0.0f, 0.0f), 60);
        const float byUp = QVector3D::dotProduct(camPos() - p0, up);
        fly(240);   // l'inerzia di su e giu' si spegne
        p0 = camPos();
        c.liftUp = true;
        fly(60);
        c.liftUp = false;
        const float byKey = QVector3D::dotProduct(camPos() - p0, up);
        fly(240);
        p0 = camPos();
        flyPad(state(QPointF(0.0, -1.0), QPointF(), 0.0f, 0.0f), 60);
        const float byDown = QVector3D::dotProduct(camPos() - p0, up);
        fly(240);
        check(byUp > 0.1f && std::abs(byUp - byKey) < 1e-3f && byDown < -0.1f && drive->current().cruise == 0.0f,
              QStringLiteral("stick sinistro in su per un secondo: la camera sale di %1 lungo il suo alto, come R (%2); "
                             "in giu' scende (%3); la crociera resta ferma")
                  .arg(double(byUp)).arg(double(byKey)).arg(double(byDown)));
    }

    // IL VOLO REGISTRATO: rifatto dal cursore, la deriva del pad non lo
    // interrompe; uno stick vero ne prende il posto e la traccia si tronca.
    {
        flyPad(state(QPointF(0.3, 0.8), QPointF(0.0, 0.4), 0.0f, 0.0f), 60);
        fly(60);
        const float tEnd = gl->sceneTime();
        m_mw->seekSceneTime(tEnd * 0.5f);
        const float endBefore = drive->trackEnd();
        flyPad(state(QPointF(0.1, -0.08), QPointF(-0.09, 0.1), 0.04f, 0.03f), 10);
        const bool kept = drive->replaying() && drive->trackEnd() == endBefore;
        const float tTake = gl->sceneTime();
        flyPad(state(QPointF(-1.0, 0.0), QPointF(), 0.0f, 0.0f), 5);
        const bool taken = !drive->replaying() && drive->trackEnd() < endBefore
                           && std::abs(drive->trackEnd() - gl->sceneTime()) <= CameraDrive::kStep + 1e-4f;
        check(kept && taken,
              QStringLiteral("volo registrato rifatto da %1 s: la deriva del pad non lo interrompe (%2); lo stick "
                             "vero ne prende il posto, la traccia si tronca e riparte dal pilota (%3)")
                  .arg(double(tTake)).arg(kept ? QStringLiteral("on") : QStringLiteral("off"))
                  .arg(taken ? QStringLiteral("on") : QStringLiteral("off")));
        halt();
    }

    // Il pad si scollega con lo stick tenuto: i comandi tornano a riposo.
    {
        pad->setTestState(state(QPointF(1.0, 0.0), QPointF(0.0, 1.0), 0.0f, 1.0f));
        pad->step(dt);
        const bool held = c.pad && c.padLeftX == 1.0f;
        emit pad->connectionChanged(false, QString());
        check(held && !c.pad && c.padLeftX == 0.0f && c.padRightY == 0.0f && c.padThrottle == 0.0f && !c.any(),
              QStringLiteral("pad scollegato con lo stick tenuto: i suoi comandi tornano a riposo"));
        pad->setTestState(rest);
    }

    // Circle spegne la guida (come Esc), Triangle la riaccende e la rispegne.
    pressButton(GamepadButton::Circle);
    const bool offByCircle = !m_mw->driveRunning() && m_mw->driveOwnsCamera();
    pressButton(GamepadButton::Triangle);
    const bool onAgain = m_mw->driveRunning();
    pressButton(GamepadButton::Triangle);
    check(offByCircle && onAgain && !m_mw->driveRunning(),
          QStringLiteral("\u25CB spegne DRIVE come Esc, \u25B3 lo riaccende e lo rispegne"));

    // Guida spenta: il pad torna a girare la vista (2.0), i comandi restano liberi.
    m_mw->stopDrive();
    {
        const QQuaternion r0 = gl->getRotationQuat();
        pad->setTestState(state(QPointF(1.0, 0.0), QPointF(), 0.0f, 0.0f));
        for (int i = 0; i < 6; ++i) pad->step(0.02f);
        pad->setTestState(rest);
        check(!m_mw->driveRunning() && !(gl->getRotationQuat() == r0) && !c.pad,
              QStringLiteral("guida spenta: lo stick sinistro torna a girare la superficie, come il mouse"));
    }

    // Nel 4D: R1 tenuto va verso W+, L1 verso W-, come X e Z.
    if (buildDriveScene(QStringLiteral("surfaces/Parametric/Surfaces/Equations/S3/Clifford's Torus.json"))) {
        pressButton(GamepadButton::Triangle);
        const bool on = m_mw->driveRunning() && m_mw->driveMovesW();
        const float w0 = drive->current().observerW;
        flyPad(withButton(rest, GamepadButton::R1), 60);
        fly(60);
        const float w1 = drive->current().observerW;
        flyPad(withButton(rest, GamepadButton::L1), 60);
        fly(60);
        const float w2 = drive->current().observerW;
        pressButton(GamepadButton::Triangle);
        check(on && w1 - w0 > 0.1f && w2 < w1 - 0.1f && !c.padWPlus && !c.padWMinus && !m_mw->driveRunning(),
              QStringLiteral("4D: R1 tenuto verso W+ (%1 -> %2), L1 verso W- (%3)")
                  .arg(double(w0)).arg(double(w1)).arg(double(w2)));
    }

    // LA SELEZIONE NELLA GUIDA E' L'AMBIENTE (scelta dell'utente, 2026-12-11).
    // Col toro selezionato, R1 spostava l'osservatore 4D e il toro cambiava
    // dimensioni (W segue il selezionato: MainWindow::driveMovesW). Ora DRIVE
    // seleziona l'ambiente, l'elenco, il selettore e Add si spengono, e ne' il
    // pad ne' l'elenco ne' Add to Scene cambiano la selezione; spenta la
    // guida, tutto torna libero.
    if (buildDriveScene(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) {
        const bool objectBefore = gl->selectedObject() == 1;
        const float w0 = gl->observerPos().w(), p0 = gl->crossSectionP();
        pressButton(GamepadButton::Triangle);
        const bool envOn = m_mw->driveRunning() && gl->selectedObject() == 0;
        const bool locked = !m_mw->m_objectList->isEnabled() && !m_mw->m_btnObjectSelector->isEnabled()
                            && !m_mw->m_btnObjectAdd->isEnabled();
        const bool movesW = m_mw->driveMovesW();
        flyPad(withButton(rest, GamepadButton::R1), 60);
        fly(30);
        const float w1 = gl->observerPos().w(), p1 = gl->crossSectionP();
        pressButton(GamepadButton::Right);
        m_mw->m_objectList->setCurrentRow(1);
        m_mw->selectSceneObjectFromUi(1);
        const int count = gl->objectCount();
        m_mw->addShapeToScene(shapePath(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json")));
        const bool stayed = gl->selectedObject() == 0 && m_mw->m_objectList->currentRow() == 0
                            && gl->objectCount() == count;
        m_mw->stopDrive();
        const bool freed = m_mw->m_objectList->isEnabled() && m_mw->m_btnObjectSelector->isEnabled()
                           && m_mw->m_btnObjectAdd->isEnabled();
        m_mw->selectSceneObjectFromUi(1);
        const bool selectable = gl->selectedObject() == 1;
        check(objectBefore && envOn && locked && w1 == w0 && p1 == p0 && stayed && freed && selectable,
              QStringLiteral("DRIVE col toro selezionato: la selezione passa all'ambiente (%1) e resta li' (pad, "
                             "elenco, Add to Scene: %2), elenco/selettore/Add spenti (%3); R1 non tocca W (W verso "
                             "l'ambiente %4: osservatore %5 -> %6, sezione %7 -> %8); spenta la guida, tutto libero "
                             "(%9) e il toro si seleziona (%10)")
                  .arg(envOn ? 1 : 0).arg(stayed ? 1 : 0).arg(locked ? 1 : 0).arg(movesW ? 1 : 0)
                  .arg(double(w0)).arg(double(w1)).arg(double(p0)).arg(double(p1)).arg(freed ? 1 : 0)
                  .arg(selectable ? 1 : 0));
    }
}

// UN REC VERO PILOTANDO (segnalato dall'utente, 2026-12-22): durante la
// registrazione tasti, mouse, tocco e pad si perdevano e la camera proseguiva
// per inerzia. Un video vero di tre secondi con la guida accesa e in crociera,
// i gesti a mano a mano che T avanza; poi un secondo video sopra il volo
// registrato, senza toccare nulla: lo rifa' com'era. Da sola: drive-rec.
void ScenarioTest::runDriveRecordingScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    CameraDrive *drive = m_mw->m_drive;
    Gamepad *pad = m_mw->m_gamepad;
    DriveControls &c = drive->controls();
    m_lines.append(QStringLiteral("-- un REC vero pilotando --"));
    if (!pad) {
        check(false, QStringLiteral("il pad esiste (MainWindow::setupGamepad)"));
        return;
    }
    auto restorePad = qScopeGuard([pad] { pad->setTestState(std::nullopt); });
    if (!buildDriveScene(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) return;
    GamepadState rest;
    rest.connected = true;
    rest.name = QStringLiteral("Test pad");
    pad->setTestState(rest);
    auto sendKey = [&](QEvent::Type type, int key) {
        QKeyEvent e(type, key, Qt::NoModifier);
        QCoreApplication::sendEvent(gl, &e);
    };
    auto mouse = [&](QEvent::Type type, const QPointF &at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent e(type, at, gl->mapToGlobal(at), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(gl, &e);
    };
    auto touch = [&](QEvent::Type type, QEventPoint::State state, const QPointF &at) {
        QEventPoint pt(1, state, at, gl->mapToGlobal(at));
        QMutableEventPoint::setPosition(pt, at);
        QTouchEvent e(type, nullptr, Qt::NoModifier, { pt });
        QCoreApplication::sendEvent(gl, &e);
    };
    const QPointF mid(gl->width() / 2.0, gl->height() / 2.0), left(gl->width() * 0.25, gl->height() * 0.6);

    m_mw->m_btnDrive->click();
    // In crociera, all'indietro (davanti c'e' il toro): l'inerzia di prima del REC.
    c.throttleDown = true;
    for (int i = 0; i < 30; ++i) drive->advance(1.0 / 60.0);
    c.throttleDown = false;
    const float cruise0 = drive->current().cruise;
    const bool collisions0 = c.collisions;

    float tBegin = -1.0f, cruiseKey = 0.0f, yaw = 0.0f, lift = 0.0f, pitch = 0.0f;
    float cruiseL2 = 0.0f, cruiseR2 = 0.0f, scaleUp = 0.0f, cruiseUp = 0.0f, scaleDown = 0.0f;
    QString hudR2, hudUp;
    bool hudLive = true;
    const auto padStep = [&](GamepadState p) { pad->setTestState(p); pad->step(1.0f / 60.0f); };
    bool focus = false, padToggled = false;
    int stage = 0;
    QElapsedTimer wall;
    qint64 wallMs = 0;
    // Il T dell'avvio: la guida va dal vivo fino al clic su REC.
    const float t0 = gl->sceneTime();
    const bool recorded = recordRealVideo(3, 30, QStringLiteral("rec-drive.mp4"), [&]() {
        const float t = gl->sceneTime();
        if (tBegin < 0.0f) {
            tBegin = t;
            wall.start();
        }
        wallMs = wall.elapsed();
        const float s = t - tBegin;
        if (stage == 0 && s > 0.1f) {
            focus = m_mw->focusWidget() == gl;
            sendKey(QEvent::KeyPress, Qt::Key_S);
            ++stage;
        } else if (stage == 1 && s > 0.6f) {
            sendKey(QEvent::KeyRelease, Qt::Key_S);
            cruiseKey = drive->current().cruise;
            mouse(QEvent::MouseButtonPress, mid, Qt::LeftButton, Qt::LeftButton);
            mouse(QEvent::MouseMove, mid + QPointF(150.0, 0.0), Qt::NoButton, Qt::LeftButton);
            ++stage;
        } else if (stage == 2 && s > 1.1f) {
            yaw = drive->current().turn.y();
            mouse(QEvent::MouseButtonRelease, mid + QPointF(150.0, 0.0), Qt::LeftButton, Qt::NoButton);
            touch(QEvent::TouchBegin, QEventPoint::Pressed, left);
            touch(QEvent::TouchUpdate, QEventPoint::Updated, left + QPointF(0.0, -60.0));
            ++stage;
        } else if (stage == 3 && s > 1.6f) {
            lift = drive->current().lift;
            touch(QEvent::TouchEnd, QEventPoint::Released, left + QPointF(0.0, -60.0));
            GamepadState p = rest;
            p.rightStick = QPointF(0.0, 1.0);
            p.buttons = 1u << int(GamepadButton::Square);
            pad->setTestState(p);
            pad->step(1.0f / 60.0f);
            padToggled = c.collisions != collisions0;
            ++stage;
        } else if (stage == 4 && s > 2.1f) {
            pitch = drive->current().turn.x();
            // I COMANDI DI VELOCITA' DEL PAD: R2, poi la croce in su e in giu'.
            cruiseL2 = drive->current().cruise;
            GamepadState p = rest;
            p.rightTrigger = 1.0f;
            padStep(p);
            ++stage;
        } else if (stage == 5 && s > 2.6f) {
            cruiseR2 = drive->current().cruise;
            hudR2 = m_mw->m_driveHud->text();
            hudLive &= m_mw->m_driveHud->isVisible() && m_mw->m_driveHud->updatesEnabled() && !gl->updatesEnabled();
            GamepadState p = rest;
            p.buttons = 1u << int(GamepadButton::Up);
            padStep(p);
            padStep(rest);
            ++stage;
        } else if (stage == 6 && s > 2.8f) {
            scaleUp = c.speedScale;
            cruiseUp = drive->current().cruise;
            hudUp = m_mw->m_driveHud->text();
            GamepadState p = rest;
            p.buttons = 1u << int(GamepadButton::Down);
            padStep(p);
            padStep(rest);
            scaleDown = c.speedScale;
            ++stage;
        }
    }, 0, 1);
    c.collisions = collisions0;
    check(recorded && std::abs(tBegin - t0) < 0.1f && focus,
          QStringLiteral("REC con la guida accesa (rec-drive.mp4, %1): sotto i dialoghi la camera non va avanti da sola "
                         "(T %2 al clic, %3 al primo fotogramma), i tasti vanno alla vista (%4)")
              .arg(recorded).arg(double(t0)).arg(double(tBegin)).arg(focus));
    check(stage == 7 && cruiseKey < cruise0 - 0.1f && yaw < -0.1f && lift > 0.05f && pitch > 0.1f && padToggled,
          QStringLiteral("durante il REC si pilota: S tenuto, crociera %1 -> %2; mouse, virata %3; tocco, salita %4; "
                         "pad, beccheggio %5 e \u25a1 per gli urti (%6)")
              .arg(double(cruise0)).arg(double(cruiseKey)).arg(double(yaw)).arg(double(lift)).arg(double(pitch))
              .arg(padToggled));
    check(cruiseR2 > cruiseL2 + 0.15f && scaleUp == 2.0f && std::abs(cruiseUp - 2.0f * cruiseR2) < 0.02f && scaleDown == 1.0f,
          QStringLiteral("velocita' dal pad nel REC: R2 per mezzo secondo, crociera %1 -> %2; croce in su, scala x%3 e "
                         "crociera %4; in giu', scala x%5")
              .arg(double(cruiseL2)).arg(double(cruiseR2)).arg(double(scaleUp)).arg(double(cruiseUp)).arg(double(scaleDown)));
    const auto firstLine = [](const QString &t) { return t.section(QLatin1Char('\n'), 0, 0); };
    check(hudLive && hudR2.contains(QStringLiteral("cruise %1").arg(double(cruiseR2), 0, 'f', 2))
              && hudUp.contains(QLatin1String("scale x2")) && m_mw->m_driveHud->parentWidget() == gl
              && m_mw->m_driveHud->isVisible(),
          QStringLiteral("nel REC l'indicatore si ridisegna sopra la vista ferma (%1): \"%2\", poi \"%3\"; finito il REC "
                         "torna suo figlio").arg(hudLive).arg(firstLine(hudR2), firstLine(hudUp)));
    check(wallMs > 2700,
          QStringLiteral("pilotando il REC non corre piu' del tempo vero: tre secondi di video in %1 ms").arg(wallMs));

    // IL VOLO GIA' REGISTRATO: da T = tBegin, niente comandi, le stesse pose; e
    // nessun freno all'esportazione finche' lo rifa'.
    m_mw->m_btnDrive->click();
    const std::vector<CameraDrive::State> flight = drive->track();
    m_mw->seekSceneTime(tBegin);
    m_mw->m_btnDrive->click();
    float err = 0.0f;
    int seen = 0;
    const bool replayed = recordRealVideo(1, 30, QStringLiteral("rec-drive-replay.mp4"), [&]() {
        const float t = gl->sceneTime();
        for (size_t i = 1; i < flight.size(); ++i) {
            if (flight[i].t < t) continue;
            const float span = flight[i].t - flight[i - 1].t;
            const float f = span > 0.0f ? (t - flight[i - 1].t) / span : 1.0f;
            const QVector3D want = flight[i - 1].pos + (flight[i].pos - flight[i - 1].pos) * f;
            err = std::max(err, (gl->cameraPlacement().column(3).toVector3D() - want).length());
            ++seen;
            break;
        }
    }, 0, 1);
    check(replayed && seen > 3 && err < 1e-3f && drive->trackEnd() >= flight.back().t - 1e-3f,
          QStringLiteral("REC sopra il volo registrato, senza comandi: lo rifa' com'era (%1 letture, scarto massimo %2)")
              .arg(seen).arg(double(err)));

    // ESC A META' REC: l'indicatore lo dice e resta (sotto, la vista ferma non
    // si ripulisce); finito il REC se ne va.
    if (!m_mw->driveRunning()) m_mw->m_btnDrive->click();
    QString stopped;
    const bool escRecorded = recordRealVideo(1, 30, QStringLiteral("rec-drive-esc.mp4"), [&]() {
        if (m_mw->driveRunning()) sendKey(QEvent::KeyPress, Qt::Key_Escape);
        else if (stopped.isEmpty() && m_mw->m_driveHud->isVisible()) stopped = m_mw->m_driveHud->text();
    }, 0, 1);
    check(escRecorded && stopped == QLatin1String("DRIVE stopped") && !m_mw->driveRunning()
              && !m_mw->m_driveHud->isVisible(),
          QStringLiteral("Esc durante il REC: l'indicatore dice \"%1\"; finito il REC non c'e' piu'").arg(stopped));
    pressNew();
}

// CIO' CHE ERA FERMO AL SAVE DI UNA SCENA resta fermo al load (segnalato
// dall'utente, 2026-12-12: master su START al Save, su STOP riaprendo): gli
// orologi di ogni oggetto e dell'ambiente, e il moto della camera, con la vista
// salvata. Cio' che girava riparte.
void ScenarioTest::runSceneStoppedScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    m_lines.append(QStringLiteral("== Scena salvata ferma: riaperta ferma =="));
    const QString kBall = QStringLiteral("surfaces/Implicit/3D/Sphere.json");
    const QString kTorus = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json");
    const QString pulsing = QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 0.2 + 0.1 * sin(t), 0.0, 0.1); }\n");
    const auto master = [&] { return m_mw->m_btnStart->text(); };
    const auto reopen = [&](const QString &file, const PresetSerializer::MotionRunState &run) {
        const QString path = m_outDir + QLatin1Char('/') + file;
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly)) return false;
        f.write(QJsonDocument(m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Stopped"), run, false)).toJson());
        f.close();
        pressNew();
        m_discardOnPrompt = true;
        const bool ok = m_mw->loadSceneFile(path);
        m_discardOnPrompt = false;
        wait(400);
        return ok && gl->objectCount() == 3;
    };
    const auto camera = [&] { return gl->cameraPlacement().column(3).toVector3D(); };

    // Due oggetti: una sfera col suo volume animato, un toro che ruota; il
    // volume e lo sfondo della scena animati.
    if (!buildScene(false, { kBall, kTorus })) return;
    const auto volumeOn = [&](int k) {
        m_mw->selectSceneObjectFromUi(k);
        wait(100);
        if (!m_mw->editingVolume()) m_mw->m_radioVolume->click();
        wait(50);
        m_mw->applyVolumeScript(pulsing);
        if (!m_mw->ui->chkBoxTexture->isChecked()) m_mw->ui->chkBoxTexture->click();
        wait(100);
    };
    volumeOn(1);
    m_mw->selectSceneObjectFromUi(2);
    gl->setSpinSpeed(0.5f);
    if (!gl->isObjectRotating(2)) m_mw->onStopClicked();
    volumeOn(0);
    const auto moving = [&] {
        return QStringLiteral("volume della scena %1, della sfera %2, toro %3, master %4")
            .arg(gl->isVolumeAnimating()).arg(gl->objectVolumeAnimating(1)).arg(gl->isObjectRotating(2)).arg(master());
    };
    PresetSerializer::MotionRunState run;
    const bool allBefore = gl->isVolumeAnimating() && gl->objectVolumeAnimating(1) && gl->isObjectRotating(2);
    bool ok = reopen(QStringLiteral("scene-running.json"), run);
    check(allBefore && ok && gl->isVolumeAnimating() && gl->objectVolumeAnimating(1) && gl->isObjectRotating(2)
              && master() == QLatin1String("STOP"),
          QStringLiteral("salvata in moto: riaperta in moto (%1)").arg(moving()));

    // Il solo volume della sfera fermo.
    m_mw->selectSceneObjectFromUi(1);
    m_mw->m_userStoppedVolumeClock = true;
    m_mw->setEditedVolumeAnimating(false);
    m_mw->updateMasterButtonState();
    ok = reopen(QStringLiteral("scene-one-stopped.json"), run);
    check(ok && gl->isVolumeAnimating() && !gl->objectVolumeAnimating(1) && gl->isObjectRotating(2)
              && master() == QLatin1String("START"),
          QStringLiteral("salvata col volume della sfera fermo: fermo solo lui (%1)").arg(moving()));

    // Il master STOP: tutto fermo, e START riparte con tutto.
    m_mw->m_btnStart->click();   // START: riparte anche la sfera
    wait(200);
    m_mw->m_btnStart->click();   // STOP
    wait(200);
    const QString stoppedLabel = master();
    ok = reopen(QStringLiteral("scene-all-stopped.json"), run);
    const bool still = ok && !gl->isVolumeAnimating() && !gl->objectVolumeAnimating(1) && !gl->isObjectRotating(2)
                       && master() == QLatin1String("START");
    const QString how = moving();
    const bool clean = !m_mw->hasUnsavedWork();
    m_mw->m_btnStart->click();
    wait(300);
    check(stoppedLabel == QLatin1String("START") && still && clean && gl->isVolumeAnimating()
              && gl->objectVolumeAnimating(1) && gl->isObjectRotating(2) && master() == QLatin1String("STOP"),
          QStringLiteral("salvata col master su START: riaperta ferma e pulita (%1; %2), e START fa ripartire tutto (%3)")
              .arg(how).arg(clean).arg(moving()));

    // IL MOTO DELLA CAMERA: le rotazioni dell'ambiente ferme, e un path fermo a
    // meta', con la vista salvata e non quella del suo inizio.
    m_mw->selectSceneObject(0);
    gl->setSpinSpeed(0.5f);
    if (!gl->isObjectRotating(0)) m_mw->startEnvironmentRotation();
    wait(200);
    run.rotating = true;
    ok = reopen(QStringLiteral("scene-camera-go.json"), run);
    const bool goes = ok && gl->isObjectRotating(0);
    m_mw->selectSceneObject(0);
    if (gl->isObjectRotating(0)) m_mw->onStopClicked();
    run.rotating = false;
    ok = reopen(QStringLiteral("scene-camera-stopped.json"), run);
    check(goes && ok && !gl->isObjectRotating(0) && master() == QLatin1String("START"),
          QStringLiteral("rotazioni dell'ambiente: in moto riparte (%1), fermo resta fermo (%2)")
              .arg(goes).arg(!gl->isObjectRotating(0)));
    m_mw->selectSceneObject(0);
    gl->setSpinSpeed(0.0f);
    m_mw->ui->lineX_P3D->setText(QStringLiteral("6*cos(t)"));
    m_mw->ui->lineY_P3D->setText(QStringLiteral("1"));
    m_mw->ui->lineZ_P3D->setText(QStringLiteral("6*sin(t)"));
    m_mw->onDeparture3DClicked();
    wait(200);
    run.path3D = true;
    ok = reopen(QStringLiteral("scene-path-go.json"), run);
    const bool pathGoes = ok && m_mw->pathRunning(CameraPaths::Path3D);
    m_mw->selectSceneObject(0);
    wait(900);
    if (m_mw->pathRunning(CameraPaths::Path3D)) m_mw->onDeparture3DClicked();
    const QVector3D halfway = camera();
    run.path3D = false;
    ok = reopen(QStringLiteral("scene-path-stopped.json"), run);
    const float err = (camera() - halfway).length();
    const bool rests = ok && !m_mw->pathRunning(CameraPaths::Path3D) && master() == QLatin1String("START");
    m_mw->m_btnStart->click();
    wait(300);
    check(pathGoes && rests && (halfway - QVector3D(6.0f, 1.0f, 0.0f)).length() > 0.2f && err < 1e-2f
              && m_mw->pathRunning(CameraPaths::Path3D),
          QStringLiteral("path della camera: in corsa riparte (%1); fermo a meta' resta fermo (%2), con la vista salvata "
                         "(scarto %3), e START lo avvia").arg(pathGoes).arg(rests).arg(err));

    // LA GEOMETRIA ANIMATA (equazione con t) e un FLUSSO GEODETICO animato, fermi
    // dal loro tasto Run/Stop; la texture di superficie con loro.
    LibraryManager lm;
    const LibraryItem breathing = lm.parseJson(
        m_root + QStringLiteral("/records/Animations/Parametric/Surfaces/Geodesic Flows/Breathing Hyperboloid.json"),
        LibraryType::Motion);
    if (!buildScene(false, { QStringLiteral("surfaces/Implicit/3D/Pulsing Sphere and Six Tori.json") })) return;
    m_mw->addPresetAsObject(breathing, breathing.name);
    wait(500);
    const auto clocks = [&] {
        QStringList l;
        for (int k = 1; k < gl->objectCount(); ++k) {
            m_mw->selectSceneObject(k);
            const MainWindow::MasterActivity a = m_mw->masterActivity();
            l << QStringLiteral("%1%2").arg(a.eqAvailable ? (a.eqRunning ? "g" : "-") : "").arg(a.texAvailable ? (a.texAnyRunning ? "t" : "-") : "");
        }
        m_mw->selectSceneObject(0);
        return l.join(QLatin1Char(' '));
    };
    const QString running = clocks();
    for (int k = 1; k < gl->objectCount(); ++k) {
        m_mw->selectSceneObject(k);
        if (gl->isObjectRotating(k)) m_mw->onStopClicked();
        m_mw->performEquationsStop();
        m_mw->m_userStoppedTexClock = true;
        gl->setSurfaceTextureAnimating(false);
    }
    m_mw->selectSceneObject(0);
    m_mw->updateMasterButtonState();
    const QString halted = clocks();
    run = PresetSerializer::MotionRunState();
    ok = reopen(QStringLiteral("scene-geometry-stopped.json"), run);
    const QString after = clocks();
    wait(500);
    check(ok && running.count(QLatin1Char('g')) == 2 && !halted.contains(QLatin1Char('g')) && after == halted
              && clocks() == halted,
          QStringLiteral("geometria animata e flusso geodetico fermi: restano fermi (in moto \"%1\", fermi \"%2\", "
                         "riaperti \"%3\")").arg(running, halted, after));

    // IL CASO SEGNALATO, col Save vero: la camera dentro una sfera grande,
    // DRIVE acceso e spento, la camera portata fuori, il master STOP, Save,
    // un'altra scena, e di nuovo aperta dal file.
    if (!buildScene(false, { kBall })) return;
    volumeOn(1);
    gl->setObjectPosition(QVector3D());
    gl->setObjectScale(75.0f);
    volumeOn(0);
    gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
    m_mw->m_btnDrive->click();
    m_mw->m_drive->controls().throttleUp = true;
    wait(600);
    m_mw->m_drive->controls().throttleUp = false;
    m_mw->m_btnDrive->click();
    gl->setCameraPos(QVector3D(0.0f, 0.0f, 303.0f));
    if (master() == QLatin1String("STOP")) m_mw->m_btnStart->click();
    wait(200);
    const QVector3D outside = camera();
    const QString label = master();
    const QString real = m_outDir + QStringLiteral("/scene-real-save.json");
    QFile::remove(real);
    m_acceptNextDialog = true;   // il messaggio della scena
    m_mw->m_presetSerializer->saveScene(real);
    m_acceptNextDialog = false;
    wait(300);
    const bool saved = QFile::exists(real) && master() == label && !gl->isVolumeAnimating();
    pressNew();
    m_discardOnPrompt = true;
    ok = m_mw->loadSceneFile(real);
    m_discardOnPrompt = false;
    wait(500);
    check(saved && ok && label == QLatin1String("START") && !m_mw->driveRunning() && master() == label
              && (camera() - outside).length() < 1e-2f,
          QStringLiteral("sfera col volume, vista da fuori, DRIVE spenta, master su START, Save: riaperta cosi' (DRIVE "
                         "accesa %1, master %2, camera a %3 dal centro)")
              .arg(m_mw->driveRunning()).arg(master()).arg(camera().length()));
    pressNew();
}
