// mainwindow_drive.cpp - MainWindow: la guida libera. Il tasto DRIVE
// della barra di stato, l'esclusivita' con gli altri moti della camera e
// l'indicatore sulla vista. Il volo e' CameraDrive (cameradrive.h); i suoi
// ganci nel resto di MainWindow (master, RESET, cursore T, passo del REC,
// caricamenti) chiamano le funzioni di qui.
// Parte della classe MainWindow divisa per argomento (mainwindow_p.h).
#include "mainwindow_p.h"
#include "gamepad.h"

#include <QPainter>

namespace {
// GLI STICK E I TASTINI DELLA GUIDA A TOCCO, disegnati sopra la vista: figlio
// del GLWidget come l'indicatore (fuori dai video, che si compongono
// offscreen). Il tocco non lo riceve (su iOS un widget figlio della vista non
// lo riceverebbe comunque): lo gestisce InputHandler sulla vista, con le stesse
// misure (CameraDrive::touchButtonRect, kTouchStickRadius).
class DriveTouchOverlay : public QWidget
{
public:
    DriveTouchOverlay(GLWidget *view, const DriveControls *controls)
        : QWidget(view), m_view(view), m_controls(controls)
    {
        setObjectName(QStringLiteral("driveTouchOverlay"));
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAttribute(Qt::WA_TranslucentBackground, true);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const DriveControls &c = *m_controls;
        // I tastini: gli urti, l'inerzia, la velocita' + e -, e nel 4D W+ e W-. Piu' scuri
        // mentre si tengono.
        static const char *const kLabels[CameraDrive::TouchButtonCount] = { "", "", "+", "\u2212", "W+", "W\u2212" };
        const bool held[CameraDrive::TouchButtonCount] = { false, false, c.throttleUp, c.throttleDown,
                                                           c.wPlus, c.wMinus };
        QFont font = p.font();
        font.setBold(true);
        font.setPixelSize(17);
        p.setFont(font);
        for (int b = 0; b < m_view->driveTouchButtons() && b < CameraDrive::TouchButtonCount; ++b) {
            const QRectF r = CameraDrive::touchButtonRect(b, size());
            p.setPen(QPen(QColor(255, 255, 255, 150), 1.5));
            p.setBrush(QColor(0, 0, 0, held[b] ? 210 : 110));
            p.drawEllipse(r);
            if (b == CameraDrive::TouchCollisions) {
                // Sbarrato anche dove gli urti non ci sono (driveCollisionsAvailable).
                paintCollisionsGlyph(p, r, c.collisions && m_view->driveCollisionsAvailable());
                continue;
            }
            if (b == CameraDrive::TouchInertia) {
                paintInertiaGlyph(p, r, c.inertia);
                continue;
            }
            p.setPen(Qt::white);
            // + e - da soli: piu' grandi, che pesino quanto W+ e W-.
            const bool sign = b == CameraDrive::TouchSpeedUp || b == CameraDrive::TouchSpeedDown;
            QFont labelFont = font;
            if (sign) labelFont.setPixelSize(24);
            p.setFont(labelFont);
            p.drawText(r, Qt::AlignCenter, QString::fromUtf8(kLabels[b]));
        }
        // Gli stick, dove sono nati: il cerchio del raggio e il pomello.
        const auto stick = [&p](bool on, const QPointF &origin, float x, float y) {
            if (!on) return;
            const qreal radius = CameraDrive::kTouchStickRadius;
            p.setPen(QPen(QColor(255, 255, 255, 120), 2.0));
            p.setBrush(QColor(0, 0, 0, 60));
            p.drawEllipse(origin, radius, radius);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 255, 255, 150));
            p.drawEllipse(origin + QPointF(x, y) * radius, 22.0, 22.0);
        };
        stick(c.touchLeft, c.touchLeftOrigin, c.touchLeftX, c.touchLeftY);
        stick(c.touchRight, c.touchRightOrigin, c.touchRightX, c.touchRightY);
    }

private:
    // Il tastino degli urti: una parete e la camera (una pallina) che la tocca;
    // sbarrato quando gli urti sono spenti e la parete si attraversa.
    static void paintCollisionsGlyph(QPainter &p, const QRectF &r, bool on)
    {
        const qreal s = r.width();
        const QPointF o = r.topLeft();
        // Spenti, la figura si attenua sotto la sbarra.
        const QColor ink = on ? QColor(Qt::white) : QColor(255, 255, 255, 150);
        p.save();
        p.setPen(QPen(ink, std::max(2.0, s * 0.07), Qt::SolidLine, Qt::RoundCap));
        p.drawLine(o + QPointF(0.68 * s, 0.22 * s), o + QPointF(0.68 * s, 0.78 * s));
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        p.drawEllipse(o + QPointF(0.46 * s, 0.5 * s), 0.15 * s, 0.15 * s);
        if (!on) paintOffBar(p, r);
        p.restore();
    }

    // Il tastino dell'inerzia: la camera (una pallina) che va avanti da sola;
    // sbarrato quando, lasciato l'acceleratore, si arresta.
    static void paintInertiaGlyph(QPainter &p, const QRectF &r, bool on)
    {
        const qreal s = r.width();
        const QPointF o = r.topLeft();
        const QColor ink = on ? QColor(Qt::white) : QColor(255, 255, 255, 150);
        p.save();
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        p.drawEllipse(o + QPointF(0.32 * s, 0.5 * s), 0.13 * s, 0.13 * s);
        p.setPen(QPen(ink, std::max(2.0, s * 0.06), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        const QPointF tip = o + QPointF(0.8 * s, 0.5 * s);
        p.drawLine(o + QPointF(0.54 * s, 0.5 * s), tip);
        p.drawPolyline(QPolygonF({ tip + QPointF(-0.12 * s, -0.12 * s), tip, tip + QPointF(-0.12 * s, 0.12 * s) }));
        if (!on) paintOffBar(p, r);
        p.restore();
    }

    // La sbarra di un interruttore spento, sottile e con un bordo scuro per
    // staccarla dalla figura.
    static void paintOffBar(QPainter &p, const QRectF &r)
    {
        const qreal s = r.width();
        const QPointF a = r.topLeft() + QPointF(0.25 * s, 0.75 * s), b = r.topLeft() + QPointF(0.75 * s, 0.25 * s);
        p.setPen(QPen(QColor(0, 0, 0, 190), s * 0.10, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(a, b);
        p.setPen(QPen(QColor(255, 110, 90), s * 0.055, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(a, b);
    }

    GLWidget *m_view;
    const DriveControls *m_controls;
};
} // namespace

bool MainWindow::driveAvailable() const
{
    // SOLO NELLE SCENE (scelta dell'utente, 2026-12-04): avviata dal tasto
    // Scene, anche vuota (si vola nello spazio, fra le pareti del reticolo), o
    // aperta da file; 3D, 4D, H3 e S3. Con una superficie sola no: per volarle
    // attorno si avvia una scena 3D e la si aggiunge. Prima volava anche li',
    // e il GO della superficie (la rotazione di un oggetto, col cielo fermo) si
    // fermava come se fosse il moto della camera, mentre lo stesso oggetto in
    // una scena continuava a girare.
    return m_drive && ui->glWidget && !ui->glWidget->isFlatView() && sceneStarted();
}

bool MainWindow::driveRunning() const { return m_drive && m_drive->isOn(); }

bool MainWindow::drivePiloted() const { return driveRunning() && !m_drive->replaying(); }

bool MainWindow::driveOwnsCamera() const { return m_drive && m_drive->ownsCamera(); }

bool MainWindow::driveTouchUi() const
{
#if defined(Q_OS_IOS) || defined(Q_OS_ANDROID)
    return true;
#else
    return m_driveTouchUiForced;
#endif
}

bool MainWindow::driveRefusesSelection(int index) const
{
    return driveRunning() && index != 0;
}

void MainWindow::refreshDriveSelectionLock()
{
    // L'elenco e il selettore li spegne solo la guida; Add lo ha gia' deciso
    // refreshObjectsUi, e qui lo si spegne soltanto.
    const bool free = !driveRunning();
    if (m_objectList) m_objectList->setEnabled(free);
    if (m_btnObjectSelector) m_btnObjectSelector->setEnabled(free);
    if (m_btnObjectAdd && !free) m_btnObjectAdd->setEnabled(false);
}

bool MainWindow::driveMovesW() const
{
    // Le condizioni dei tasti P+/P- (setNavControlsEnabled): in Ray Marching, e
    // sull'ambiente di una scena 3D, solo dove la sezione si inclina.
    if (implicitMode() || (sceneEnvironmentSelected() && !sceneIs4D())) return selectedRotates4D();
    return true;
}

void MainWindow::setupDrive()
{
    m_drive = new CameraDrive(ui->glWidget, [this] { return m_isRecording || m_recSetup; },
                              [this] { return driveMovesW(); }, this);
    // I comandi arrivano alla guida finche' e' accesa, anche durante il REC: li'
    // il passo e' quello del recorder (advanceSceneBy), e si pilota lo stesso.
    ui->glWidget->setDriveControls(&m_drive->controls(), [this] { return driveRunning(); });
    // Gli urti (tasto C) e l'inerzia (tasto V) come li si e' lasciati l'ultima
    // volta; li salva stopDrive.
    m_drive->controls().collisions = QSettings().value(QStringLiteral("drive/collisions"), true).toBool();
    m_drive->controls().inertia = QSettings().value(QStringLiteral("drive/inertia"), true).toBool();
    connect(ui->glWidget, &GLWidget::driveExitRequested, this, [this] {
        if (driveRunning()) stopDrive(/*resumeEnvironmentMotion=*/true);   // Esc
    });
    // Guidare muove la vista: il lavoro da salvare, come un trascinamento.
    connect(m_drive, &CameraDrive::userDrove, this, [this] { noteViewControlUsed(); });
    connect(m_drive, &CameraDrive::stepped, this, &MainWindow::refreshDriveHud);
    if (m_btnDrive) {
        m_btnDrive->setToolTip(QStringLiteral(
            "Fly the camera freely through a scene (R\u00B3, 4D, H\u00B3 or S\u00B3). "
            "To fly around a single surface, start an R\u00B3 scene and add it. While it is on:\n"
            "W / S: speed up / down; the speed stays when you let go (below zero, backwards); Space: brake.\n"
            "A / D or Left / Right: turn; Up / Down: nose up / down; Q / E: roll.\n"
            "R / F: rise / sink; Z / X: toward W (4D: from outside it looks like a zoom). Shift: faster.\n"
            "+ / -: double or halve all the speeds (for large or small scenes).\n"
            "C: collisions on / off (on, the camera slides along the surfaces instead of passing through).\n"
            "V: inertia on / off (off, the camera stops when you let go of the speed control).\n"
            "Mouse: drag as a stick to steer, right-drag to roll, wheel for speed.\n"
            "Touch: the left thumb rises, sinks and turns, the right thumb pitches and rolls; "
            "double tap to brake; on the right, + and \u2212 change the speed (it stays when you let go), "
            "W+ and W\u2212 go toward W, the two top buttons turn the inertia and the collisions on and off.\n"
            "Game controller: R2 / L2 change the speed (like the wheel; it stays when you let go); "
            "the left stick up / down rises and sinks, sideways it turns; the right stick pitches and rolls; "
            "\u2715 brakes, L1 / R1 go toward W, L3 (pressing the left stick) makes everything faster, "
            "up / down on the D-pad double or halve the speeds, left / right turn the inertia on and off, "
            "\u25A1 turns the collisions on and off, "
            "\u25CB stops, \u25B3 turns DRIVE on and off.\n"
            "Esc or DRIVE again: stop; the camera motion that DRIVE had stopped (rotations or path) starts again, "
            "and the flight is dropped. The master STOP stops DRIVE too, keeping the flight; START never restarts it.\n"
            "The flight is recorded on the scene time T: RESET goes back to its start, and the T slider and REC "
            "play it again (to record it, press RESET and REC while DRIVE is on).\n"
            "Off outside a scene."));
        connect(m_btnDrive, &QPushButton::clicked, this, &MainWindow::onDriveClicked);
    }
    refreshDriveButton();
}

void MainWindow::onDriveClicked()
{
    if (driveRunning()) stopDrive(/*resumeEnvironmentMotion=*/true);
    else startDrive();
}

void MainWindow::startDrive()
{
    GLWidget *gl = ui->glWidget;
    if (!driveAvailable() || driveRunning()) return;
    // Il moto della camera dell'ambiente e' uno: si fermano il path e le
    // rotazioni dell'ambiente (il giro di tutta la scena attorno al centro);
    // gli oggetti continuano coi loro moti. Quello in corso si ricorda:
    // spegnendo DRIVE riparte (m_driveStoppedMotion). Rientrando in un volo
    // fermo, con niente in moto, resta quello ricordato prima.
    if (gl->isObjectRotating(0)) m_driveStoppedMotion = QStringLiteral("rotation");
    else if (pathRunning(CameraPaths::Path4D)) m_driveStoppedMotion = QStringLiteral("path4D");
    else if (pathRunning(CameraPaths::Path3D)) m_driveStoppedMotion = QStringLiteral("path3D");
    else if (!driveOwnsCamera()) m_driveStoppedMotion.clear();
    stopPathAnimations();
    stopRotationMotion();
    m_userStoppedCameraMotion = false;
    m_scene.lastCameraMotion = QStringLiteral("drive");
    // DA UNA VISTA ESTERNA DI UNA SCENA CURVA (la palla di Poincare' di H3,
    // la stereografica e la carta ortogonale di S3) si vola in prima persona:
    // si passa alla prospettiva, e spegnendo si torna alla vista di prima
    // (scelta dell'utente per H3, 2026-11-28; S3 fa lo stesso). Da fuori,
    // volando, la palla scivolava nello schermo e non si vedeva dove si stava
    // andando; nella carta di S3 la camera non si vede affatto.
    m_driveLeftProjection = gl->curvedOutsideView() ? gl->projectionMode : -1;
    if (m_driveLeftProjection >= 0) {
        gl->setProjectionMode(GLWidget::Perspective4D);
        updateProjectionButtonText();
    }
    // La selezione passa all'ambiente e ci resta (driveRefusesSelection).
    if (gl->selectedObject() != 0) selectSceneObjectFromUi(0);
    m_drive->start();
    refreshObjectsUi();
    // Un pad che si scollega a guida accesa rilascia i suoi comandi (vedi
    // CameraDrive::onGamepadConnection). Qui e non in setupDrive: il pad lo
    // crea setupGamepad, dopo.
    if (m_gamepad)
        connect(m_gamepad, &Gamepad::connectionChanged, m_drive, &CameraDrive::onGamepadConnection,
                Qt::UniqueConnection);
    // I tasti arrivano alla vista.
    gl->setFocus(Qt::OtherFocusReason);
    updateViewButtonsEnabled();   // spenti i tasti a scatto dei dock 3D/4D
    updateMasterButtonState();
    refreshDriveButton();
    refreshDriveHud();
    // Il cursore T muove ora il volo: subito, non al prossimo giro del suo timer.
    refreshSceneTime();
}

bool MainWindow::handleDrivePadButton(GamepadButton button)
{
    if (!m_drive) return false;
    if (button == GamepadButton::Triangle) {
        // Il tasto DRIVE col suo clic: le stesse condizioni.
        if (m_btnDrive && m_btnDrive->isEnabled()) m_btnDrive->click();
        return true;
    }
    if (!driveRunning()) return false;
    switch (button) {
    case GamepadButton::Circle: stopDrive(/*resumeEnvironmentMotion=*/true); break;
    case GamepadButton::Square: m_drive->controls().toggleCollisions(); break;   // come il tasto C
    case GamepadButton::Left:
    case GamepadButton::Right:  m_drive->controls().toggleInertia(); break;      // come il tasto V
    case GamepadButton::Up:     m_drive->controls().scaleSpeeds(true); break;
    case GamepadButton::Down:   m_drive->controls().scaleSpeeds(false); break;
    default: break;
    }
    return true;
}

void MainWindow::stopDrive(bool resumeEnvironmentMotion)
{
    if (!driveRunning()) return;
    m_drive->stop();
    QSettings().setValue(QStringLiteral("drive/collisions"), m_drive->controls().collisions);
    QSettings().setValue(QStringLiteral("drive/inertia"), m_drive->controls().inertia);
    // Di nuovo fuori, nella vista da cui si era partiti (in volo nelle scene
    // curve la proiezione non cambia: driveLocksProjection).
    GLWidget *gl = ui->glWidget;
    if (m_driveLeftProjection >= 0 && gl && gl->curvedSpace() && gl->projectionMode == GLWidget::Perspective4D) {
        gl->setProjectionMode(m_driveLeftProjection);
        updateProjectionButtonText();
    }
    m_driveLeftProjection = -1;
    // Fermata dall'utente, come lo Stop di un path: un Invio su un campo non la riaccende.
    m_userStoppedCameraMotion = true;
    // IL MOTO CHE DRIVE AVEVA FERMATO riparte (m_driveStoppedMotion), e
    // partendo congeda il volo (T ha un solo padrone). Prima di
    // riallineare tasti e indicatore: lo fanno qui sotto, a moto ripartito.
    const QString resume = resumeEnvironmentMotion ? m_driveStoppedMotion : QString();
    if (resume == QLatin1String("rotation")) startEnvironmentRotation();
    else if (resume == QLatin1String("path4D") && !pathRunning(CameraPaths::Path4D)) onDepartureClicked();
    else if (resume == QLatin1String("path3D") && !pathRunning(CameraPaths::Path3D)) onDeparture3DClicked();
    updateViewButtonsEnabled();
    updateMasterButtonState();
    refreshDriveButton();
    refreshDriveHud();
    refreshSceneTime();
    refreshObjectsUi();   // di nuovo libera la selezione
}

void MainWindow::releaseDriveCamera()
{
    // La vista esterna da cui si era partiti, e il moto fermato, erano di quel volo.
    m_driveLeftProjection = -1;
    m_driveStoppedMotion.clear();
    if (!driveOwnsCamera()) return;
    m_drive->release();
    if (m_scene.lastCameraMotion == QLatin1String("drive")) m_scene.lastCameraMotion.clear();
    updateViewButtonsEnabled();
    refreshDriveButton();
    refreshDriveHud();
    refreshSceneTime();
    // Una guida accesa congedata cosi' lascia libera la selezione.
    if (m_objectList && !m_objectList->isEnabled()) refreshObjectsUi();
}

bool MainWindow::driveLocksProjection() const
{
    // E durante il REC (enterRecordingUi): la cattura e' decisa all'avvio.
    return m_isRecording || (driveRunning() && ui->glWidget && ui->glWidget->curvedSpace());
}

void MainWindow::refreshProjectionForDrive()
{
    if (!m_btnProjection) return;
    const bool locked = driveLocksProjection();
    const bool wasLocked = !m_btnProjection->isEnabled();
    m_btnProjection->setEnabled(!locked);
    // Spento, il tooltip dice perche'; riacceso, torna quello della vista
    // (updateProjectionButtonText, che richiama qui: a tasto gia' acceso).
    if (locked && m_isRecording)
        m_btnProjection->setToolTip(QStringLiteral(
            "Not while a video is being recorded: the capture is set when the recording starts."));
    else if (locked)
        m_btnProjection->setToolTip(QStringLiteral(
            "While DRIVE flies in a hyperbolic or spherical scene the view stays Perspective, from the camera: the "
            "views from outside show a model of the space, where the camera cannot be seen. Stop DRIVE to change it."));
    else if (wasLocked)
        updateProjectionButtonText();
}

void MainWindow::refreshDriveButton()
{
    refreshProjectionForDrive();
    if (!m_btnDrive) return;
    const bool on = driveRunning();
    m_btnDrive->setText(on ? QStringLiteral("STOP DRIVE") : QStringLiteral("DRIVE"));
    // Solo in una scena, non in vista 2D (driveAvailable). In volo resta
    // acceso: fermarla si puo' sempre. Non durante il REC (enterRecordingUi):
    // li' si pilota, ma il moto della camera e' quello dell'avvio.
    m_btnDrive->setEnabled(!m_isRecording && (on || driveAvailable()));
}

void MainWindow::refreshDriveHud()
{
    GLWidget *gl = ui->glWidget;
    if (!gl || !m_drive) return;
    if (!driveRunning()) {
        // Fermata durante il REC: sotto l'indicatore la vista non si ridisegna,
        // e nascosto resterebbe dipinto; lo toglie la fine del REC.
        if (m_driveHud && m_isRecording && m_driveHud->isVisible()) m_driveHud->setText(QStringLiteral("DRIVE stopped"));
        else if (m_driveHud) m_driveHud->hide();
        if (m_driveTouchOverlay) m_driveTouchOverlay->hide();
        gl->setDriveTouchButtons(0);
        return;
    }
    // I comandi a tocco: tastini degli urti, dell'inerzia, + e -, e W dove si va verso W.
    const bool touch = driveTouchUi();
    gl->setDriveTouchButtons(!touch ? 0 : driveMovesW() ? CameraDrive::TouchButtonCount : CameraDrive::TouchWPlus);
    if (touch) {
        if (!m_driveTouchOverlay) m_driveTouchOverlay = new DriveTouchOverlay(gl, &m_drive->controls());
        if (m_driveTouchOverlay->geometry() != gl->rect()) m_driveTouchOverlay->setGeometry(gl->rect());
        m_driveTouchOverlay->show();
        m_driveTouchOverlay->raise();
        m_driveTouchOverlay->update();
    } else if (m_driveTouchOverlay) {
        m_driveTouchOverlay->hide();
    }
    if (!m_driveHud) {
        // Figlio della vista come il messaggio della scena (SceneHintOverlay):
        // sopra la scena, fuori dai video, che si compongono offscreen.
        m_driveHud = new QLabel(gl);
        m_driveHud->setObjectName(QStringLiteral("driveHud"));
        m_driveHud->setTextFormat(Qt::PlainText);
        m_driveHud->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    }
    const CameraDrive::State &s = m_drive->current();
    QString status = QStringLiteral("DRIVE   speed %1   cruise %2")
                         .arg(double(s.speed), 0, 'f', 2)
                         .arg(double(s.cruise), 0, 'f', 2);
    const float scale = m_drive->controls().speedScale;
    if (scale != 1.0f)
        status += scale > 1.0f ? QStringLiteral("   scale x%1").arg(double(scale))
                               : QStringLiteral("   scale 1/%1").arg(double(1.0f / scale));
    if (driveMovesW())
        status += QStringLiteral("   W %1").arg(double(gl->cutsSection() ? s.sectionP : s.observerW), 0, 'f', 2);
    // Senza compute shader gli urti non ci sono: lo si dice, e le legende non
    // offrono un interruttore che non farebbe niente.
    const bool canCollide = gl->driveCollisionsAvailable();
    if (!canCollide) status += QStringLiteral("   collisions unavailable on this device");
    else if (!m_drive->controls().collisions) status += QStringLiteral("   collisions off");
    if (!m_drive->controls().inertia) status += QStringLiteral("   inertia off");
    if (m_drive->replaying()) status += QStringLiteral("   REPLAY: touch a control to take over");
    QString keys;
    if (m_gamepad && m_gamepad->isConnected()) {
        // Il pad: assi e pulsanti (handleDrivePadButton, DriveControls::setPad).
        keys = QStringLiteral("R2 / L2: speed   Left stick: rise / sink and turn   Right stick: pitch and roll   "
                              "\u2715 brake   L3 faster   \u2191 \u2193 scale   \u2190 \u2192 inertia");
        if (canCollide) keys += QStringLiteral("   \u25A1 collisions");
        keys += QStringLiteral("   \u25CB stop");
        if (driveMovesW()) keys += QStringLiteral("   L1 / R1 toward W");
    } else if (touch) {
        keys = QStringLiteral("Left thumb: rise / sink and turn   Right thumb: pitch and roll   Double tap: brake");
        keys += canCollide ? QStringLiteral("   Top buttons: inertia, collisions")
                           : QStringLiteral("   Top left button: inertia");
        keys += QStringLiteral("   + \u2212 speed");
        if (driveMovesW()) keys += QStringLiteral("   W+ W\u2212 toward W");
    } else {
        keys = QStringLiteral("W/S speed  A/D turn  Up/Down pitch  Q/E roll  R/F up/down");
        if (driveMovesW()) keys += QStringLiteral("  Z/X toward W");
        keys += QStringLiteral("  Space brake  Shift faster  +/- scale  V inertia");
        if (canCollide) keys += QStringLiteral("  C collisions");
        keys += QStringLiteral("  Esc stop");
    }
    // DURANTE IL REC la vista non si ridisegna (setUpdatesEnabled(false) del
    // recorder), e con lei i suoi figli: l'indicatore restava ai numeri
    // dell'avvio, e cambiando velocita' sembrava che non succedesse niente
    // (segnalato dall'utente, 2026-12-22). Li' passa al genitore della vista,
    // sopra di lei nello stesso punto; finito il REC torna suo figlio. Nei video
    // non entra comunque. Con lo sfondo pieno: sotto di lui la vista non si
    // ripulisce, e quello trasparente si sommava a se stesso a ogni numero.
    QWidget *host = m_isRecording && gl->parentWidget() ? gl->parentWidget() : gl;
    if (m_driveHud->parentWidget() != host || m_driveHud->styleSheet().isEmpty()) {
        m_driveHud->setParent(host);
        m_driveHud->setStyleSheet(QStringLiteral(
            "QLabel#driveHud {"
            "  color: #ffffff;"
            "  background-color: %1;"
            "  border: 1px solid rgba(255, 255, 255, 70);"
            "  border-radius: 6px;"
            "  padding: 4px 10px;"
            "  font-size: 12px;"
            "}").arg(host == gl ? QStringLiteral("rgba(0, 0, 0, 150)") : QStringLiteral("rgb(40, 40, 40)")));
    }
    const QPoint origin = host == gl ? QPoint() : gl->pos();
    const QString text = status + QLatin1Char('\n') + keys;
    // Su una riga se ci sta; altrimenti a capo entro la vista (un telefono),
    // lasciando libera la colonna dei tastini a tocco.
    const int maxWidth = std::max(120, gl->width() - 24 - (touch ? 80 : 0));
    if (m_driveHud->text() != text || m_driveHud->width() > maxWidth) {
        const QSize before = m_driveHud->size();
        m_driveHud->setText(text);
        m_driveHud->setWordWrap(false);
        const QSize oneLine = m_driveHud->sizeHint();
        if (oneLine.width() <= maxWidth) {
            m_driveHud->resize(oneLine);
        } else {
            m_driveHud->setWordWrap(true);
            m_driveHud->resize(maxWidth, m_driveHud->heightForWidth(maxWidth));
        }
        // Nel REC non si stringe: la parte scoperta resterebbe dipinta.
        if (host != gl) m_driveHud->resize(m_driveHud->size().expandedTo(before));
    }
    m_driveHud->move(origin + QPoint(12, std::max(0, gl->height() - m_driveHud->height() - 12)));
    m_driveHud->show();
    m_driveHud->raise();
}

void MainWindow::applyDriveFlight(const LibraryItem &d)
{
    // Solo in una scena (la chiama loadSceneFile, a spazio deciso); in vista
    // 2D si', la camera e' pronta per il 3D.
    if (!m_drive || d.driveFlight.isEmpty() || !ui->glWidget || !sceneStarted()) return;
    // Di un altro spazio (un volo di H3 in un record fuori da una scena, uno
    // di S3 in una scena H3) o un file guasto: nessun volo, la camera e'
    // quella salvata.
    if (!m_drive->loadJson(d.driveFlight)) return;
    if (const std::optional<float> at = CameraDrive::stoppedAt(d.driveFlight)) {
        // Salvato a guida spenta: spenta, al T e con la vista di allora.
        m_drive->seekTo(*at);
        m_userStoppedCameraMotion = true;
        updateViewButtonsEnabled();
        updateMasterButtonState();
    } else {
        m_drive->applyAt(ui->glWidget->sceneTime());
        if (d.activeMotion == QLatin1String("drive")) startDrive();
    }
    refreshDriveButton();
    refreshSceneTime();
}
