// mainwindow_motion.cpp - MainWindow: moti della camera -- path 4D e 3D, rotazioni,
// navigazione, proiezione e FOV.
// Parte della classe MainWindow divisa per argomento (mainwindow_p.h).
#include "mainwindow_p.h"

#include <QGridLayout>

// Dock 3D e 4D: rotazioni, path, navigazione. Parte del costruttore, nell'ordine in cui la chiama.
void MainWindow::setupMotionDocks()
{
    // =========================================================================
    // 8. MOTION, PATHS & NAVIGATION
    // =========================================================================
    float omega = 0.0f, phi = 0.0f, psi = 0.0f;
    refreshRotationSpeedLabels();

    ui->glWidget->setRotation4D(omega, phi, psi);
    ui->glWidget->addObjectRotation(30.0f, 30.0f, 0.0f);
    ui->glWidget->setNutationSpeed(0.0f); ui->glWidget->setPrecessionSpeed(0.0f); ui->glWidget->setSpinSpeed(0.0f);
    ui->glWidget->setOmegaSpeed(0.0f); ui->glWidget->setPhiSpeed(0.0f); ui->glWidget->setPsiSpeed(0.0f);

    ui->btnStart_2->setText("GO");

    m_scene.lightingMode4D = 0;
    ui->glWidget->setLightingMode4D(0);
    ui->btnLightMode->setText("Directional Lighting");

    connect(ui->btnLightMode, &QPushButton::clicked, this, [this](){
        QString xEq = m_scene.eq.x.trimmed(); QString yEq = m_scene.eq.y.trimmed();
        QString zEq = m_scene.eq.z.trimmed(); QString pEq = m_scene.eq.p.trimmed();

        auto isNullCoord = [](const QString &s) { return s.isEmpty() || s == "0" || s == "0.0"; };

        // Sui TUBI Slice non c'e' (si basa sulla sezione 3D di una superficie):
        // restano Directional e Observer, vedi tubeLight4D in surface.vert.
        bool isDegenerate4D = tubesShown() || isNullCoord(xEq) || isNullCoord(yEq)
                              || isNullCoord(zEq) || isNullCoord(pEq);
        int numModes = (!isDegenerate4D) ? 3 : 2;
        m_scene.lightingMode4D = (m_scene.lightingMode4D + 1) % numModes;

        switch (m_scene.lightingMode4D) {
        case 0: ui->glWidget->setLightingMode4D(0); ui->btnLightMode->setText("Directional Lighting"); break;
        case 1: ui->glWidget->setLightingMode4D(1); ui->btnLightMode->setText("Observer Lighting"); break;
        case 2: ui->glWidget->setLightingMode4D(2); ui->btnLightMode->setText("Slice Lighting"); break;
        }
    });

    navTimer = new QTimer(this); navTimer->setInterval(30);
    connect(navTimer, &QTimer::timeout, this, &MainWindow::onNavTimerTick);
    // Tenuto premuto oltre 400 ms (come le frecce degli spinbox, vedi
    // UiStyleManager) il tasto passa alla ripetizione continua.
    m_navRepeatDelay = new QTimer(this);
    m_navRepeatDelay->setSingleShot(true);
    m_navRepeatDelay->setInterval(400);
    connect(m_navRepeatDelay, &QTimer::timeout, this, [this] {
        if (!activeNavActions.isEmpty()) navTimer->start();
    });

    // I path della camera: orologi, tempi, posa e camera (camerapaths.h).
    // Fermi durante il REC: li avanza il recorder, col dt del suo frame.
    m_paths = new CameraPaths(ui->glWidget, m_scene, [this] { return m_isRecording; }, this);

    // Il tasto e' di cio' che e' selezionato; onDeparture*Clicked resta la camera,
    // che master, load e reset comandano qualunque sia il selezionato.
    ui->btnDeparture->setEnabled(false);
    connect(ui->btnDeparture, &QPushButton::clicked, this, [this] {
        if (pathFieldsShowObject()) onObjectPathGoClicked(SurfaceEngine::ObjectPath4D);
        else onDepartureClicked();
    });
    ui->btnDeparture3D->setEnabled(false);
    connect(ui->btnDeparture3D, &QPushButton::clicked, this, [this] {
        if (pathFieldsShowObject()) onObjectPathGoClicked(SurfaceEngine::ObjectPath3D);
        else onDeparture3DClicked();
    });
    // Il mouse sulla traiettoria a path in corsa, e i RESET accanto ai Departure.
    setupPathReshape();
    // La guida libera (mainwindow_drive.cpp).
    setupDrive();

    m_scene.pathViewMode4D = ModeTangential;
    m_scene.pathViewMode3D = ModeTangential;
    // Enabled iniziale ai View: deciso da updateViewButtonsEnabled (campi path
    // vuoti all'avvio -> spenti, come il Departure; si accendono compilandoli).
    ui->pushView->setText("Tangent View"); ui->pushView->setEnabled(false); connect(ui->pushView, &QPushButton::clicked, this, &MainWindow::onToggleViewClicked);
    ui->pushView3D->setText("Tangent View"); ui->pushView3D->setEnabled(false); connect(ui->pushView3D, &QPushButton::clicked, this, &MainWindow::onToggleView3DClicked);

    connect(ui->lineX_P, &QLineEdit::textChanged, this, &MainWindow::checkPathFields);
    connect(ui->lineY_P, &QLineEdit::textChanged, this, &MainWindow::checkPathFields);
    connect(ui->lineZ_P, &QLineEdit::textChanged, this, &MainWindow::checkPathFields);
    connect(ui->lineP_P, &QLineEdit::textChanged, this, &MainWindow::checkPathFields);

    // Alpha/Beta/Gamma NON sono connessi: non accendono il Departure (solo le
    // COORDINATE lo fanno, vedi hasPath4DInput), quindi il loro textChanged
    // ricalcolerebbe sempre lo stesso esito. Collegarli direbbe il contrario.

    connect(ui->lineX_P3D, &QLineEdit::textChanged, this, &MainWindow::checkPath3DFields);
    connect(ui->lineY_P3D, &QLineEdit::textChanged, this, &MainWindow::checkPath3DFields);
    connect(ui->lineZ_P3D, &QLineEdit::textChanged, this, &MainWindow::checkPath3DFields);
    // lineR_P3D (rollio) idem: fuori dal gate, vedi hasPath3DInput.

    // Le espressioni dei path possono usare le costanti A..F/S: scrivere una
    // costante in un campo path deve sbloccarne l'edit come nelle equazioni.
    for (QLineEdit* pathEdit : { ui->lineX_P, ui->lineY_P, ui->lineZ_P, ui->lineP_P,
                                 ui->lineAlpha_P, ui->lineBeta_P, ui->lineGamma_P,
                                 ui->lineX_P3D, ui->lineY_P3D, ui->lineZ_P3D, ui->lineR_P3D }) {
        // Il path di un oggetto sblocca le sue costanti appena scritte.
        connect(pathEdit, &QLineEdit::textEdited, this, [this] {
            if (!pathFieldsShowObject()) m_constantsEditPending = true;
        });
        connect(pathEdit, &QLineEdit::textChanged, this, &MainWindow::updateConstantsUIState);
        // Un path scritto (o svuotato) cambia cio' che il master avrebbe da
        // accendere: il suo testo va rifatto (vedi masterActivity).
        connect(pathEdit, &QLineEdit::textChanged, this, &MainWindow::updateMasterButtonState);
    }

    // (L'Invio sui campi path passa dai filtri tastiera desktop/mobile, che
    // consumano il Return e chiamano commitPathFieldOnEnter: connettere qui
    // returnPressed non servirebbe, il segnale non viene mai emesso.)

    // Stessa ragione per i limiti U/V/W, che ammettono A..F/S: scrivere "2*A"
    // in uMax sblocca subito slider e casella di A. Qui SOLO lo stato dell'UI
    // delle costanti: il limite si applica alla conferma del campo (Invio o
    // uscita), mai su textChanged -- altrimenti la mesh si rigenererebbe a ogni
    // carattere digitato.
    for (QLineEdit* limitEdit : { ui->uMinEdit, ui->uMaxEdit,
                                  ui->vMinEdit, ui->vMaxEdit,
                                  ui->wMinEdit, ui->wMaxEdit }) {
        connect(limitEdit, &QLineEdit::textEdited, this, [this] { m_constantsEditPending = true; });
        connect(limitEdit, &QLineEdit::textChanged, this, &MainWindow::updateConstantsUIState);

        // Il dominio fa parte della definizione della superficie: toccarlo
        // riaccende il Run one-shot, esattamente come toccare X/Y/Z/P
        // (markUserEdit). Senza questo, cambiando i SOLI limiti il tasto
        // restava spento e non c'era piu' alcun modo di applicarli, ora che
        // non si applicano piu' da soli all'Invio.
        connect(limitEdit, &QLineEdit::textEdited, this, [this](const QString&) {
            if (!m_uiReady) return;
            QWidget* w = qobject_cast<QWidget*>(sender());
            noteSceneEdited(w);
            m_parametricApplied = false;
            // Modifica DELL'UTENTE in attesa di conferma. textEdited (non
            // textChanged) scatta solo per la digitazione: i setText di preset,
            // reset e cambio tab non lo emettono, e non devono far validare
            // nulla all'uscita dal campo.
            if (w) setUserEditPending(w, true);
            updateMasterButtonState();
        });

        // Conferma del campo al CAMBIO DI FOCUS, non solo con l'Invio: valida
        // il numero (popup se illeggibile o min>=max) e registra il dominio --
        // che entra a schermo subito se la superficie e' in moto, al Run se e'
        // ferma. L'Invio arriva qui dai filtri tastiera, che consumano il
        // Return prima che QLineEdit emetta returnPressed; editingFinished
        // copre chi si limita a cliccare altrove.
        connect(limitEdit, &QLineEdit::editingFinished, this, [this, limitEdit]() {
            if (!m_uiReady) return;
            // Solo se c'e' una digitazione da confermare. Qt emette
            // editingFinished a ogni perdita di focus -- anche entrando e
            // uscendo da un campo senza toccarlo, e anche subito dopo il
            // clearFocus() del filtro tastiera sull'Invio: senza questa
            // guardia il campo verrebbe validato (e il popup mostrato) due
            // volte, o per un testo che l'utente non ha mai scritto.
            // Il controllo-e-consuma del flag sta dentro commitLimitFieldOnEnter,
            // sede unica: farlo anche qui lo consumerebbe prima, e la chiamata
            // del filtro tastiera che segue il clearFocus() tornerebbe a
            // rivalidare (due popup per un solo Invio).
            commitLimitFieldOnEnter(limitEdit->objectName());
        });
    }

    // LIMITI PER-MESH (pannello Multi Mesh). Stesso cablaggio dei limiti
    // globali qui sopra -- textEdited per registrare la digitazione in attesa,
    // editingFinished per confermarla -- ma con due assenze deliberate:
    //  - updateConstantsUIState: questi campi accettano gli stessi A..F/S, ma
    //    lo sblocco delle costanti lo decidono gia' i campi globali e le
    //    equazioni. Agganciarli qui non aggiungerebbe nulla e farebbe girare
    //    il ricalcolo a ogni carattere.
    //  - m_parametricApplied / updateMasterButtonState: il Run dello script
    //    RISCRIVE questi domini, quindi accendere il tasto Run come se ci
    //    fosse qualcosa "da applicare" direbbe il contrario del vero. Il
    //    dominio per-mesh si applica da se' alla conferma del campo.
    for (QLineEdit* meshLimitEdit : { ui->meshUMinEdit, ui->meshUMaxEdit,
                                      ui->meshVMinEdit, ui->meshVMaxEdit }) {
        if (!meshLimitEdit) continue;

        connect(meshLimitEdit, &QLineEdit::textEdited, this, [this](const QString&) {
            if (!m_uiReady) return;
            QWidget* w = qobject_cast<QWidget*>(sender());
            // La scena e' cambiata come per ogni altro comando di aspetto
            // per-mesh: il dominio di una fascia fa parte di cio' che il
            // record salva.
            noteSceneEdited(w);
            if (w) setUserEditPending(w, true);
        });

        connect(meshLimitEdit, &QLineEdit::editingFinished, this, [this, meshLimitEdit]() {
            if (!m_uiReady) return;
            commitMeshLimitFieldOnEnter(meshLimitEdit->objectName());
        });
    }

    connectNavButton(ui->btnForward, GLWidget::MoveForward); connectNavButton(ui->btnBackward, GLWidget::MoveBack);
    connectNavButton(ui->btnLeft, GLWidget::MoveLeft); connectNavButton(ui->btnRight, GLWidget::MoveRight);
    connectNavButton(ui->btnDown, GLWidget::MoveDown); connectNavButton(ui->btnUp, GLWidget::MoveUp);
    connectNavButton(ui->btnRollLeft, GLWidget::RollLeft); connectNavButton(ui->btnRollRight, GLWidget::RollRight);
    connectNavButton(ui->btnXPlus,  GLWidget::ObsMoveXPos); connectNavButton(ui->btnXMinus, GLWidget::ObsMoveXNeg);
    connectNavButton(ui->btnYPlus,  GLWidget::ObsMoveYPos); connectNavButton(ui->btnYMinus, GLWidget::ObsMoveYNeg);
    connectNavButton(ui->btnZPlus,  GLWidget::ObsMoveZPos); connectNavButton(ui->btnZMinus, GLWidget::ObsMoveZNeg);
    connectNavButton(ui->btnPPlus,  GLWidget::ObsMovePPos); connectNavButton(ui->btnPMinus, GLWidget::ObsMovePNeg);
    connectNavButton(ui->btnOmegaAhead, GLWidget::RotOmegaPos); connectNavButton(ui->btnOmegaRear,  GLWidget::RotOmegaNeg);
    connectNavButton(ui->btnPhiRear, GLWidget::RotPhiNeg); connectNavButton(ui->btnPhiAhead,  GLWidget::RotPhiPos);
    connectNavButton(ui->btnPsiAhead,   GLWidget::RotPsiPos); connectNavButton(ui->btnPsiRear,    GLWidget::RotPsiNeg);
}


void MainWindow::switchTo3DMode()
{   updateLayoutForMode(1);
    ui->glWidget->set4DLighting(false);
    updateProjectionButtonText();
}

void MainWindow::switchTo4DMode() {
    updateLayoutForMode(2);
    ui->glWidget->set4DLighting(true);
    updateProjectionButtonText();
}

void MainWindow::update4DButtonState()
{
    // 1. Controllo Equazione P
    QString pText = m_scene.eq.p.trimmed();

    // Gestione Virgola/Punto
    QString sanitizedP = pText;
    sanitizedP.replace(",", ".");

    bool isNumber;
    float val = sanitizedP.toFloat(&isNumber);

    bool isEquation3D = true;

    if (!pText.isEmpty()) {
        if (isNumber) {
            if (std::abs(val) > 0.001f) {
                isEquation3D = false;
            }
        } else {
            isEquation3D = false;
        }
    }

    // 2. Controllo Rotazione 4D (Angoli Omega, Phi, Psi)
    bool has4DRotation = false;
    if (ui->glWidget) {
        float eps = 0.01f;
        bool angleNonZero = (std::abs(ui->glWidget->getOmega()) > eps ||
                             std::abs(ui->glWidget->getPhi())   > eps ||
                             std::abs(ui->glWidget->getPsi())   > eps);
        has4DRotation = angleNonZero;
    }

    // 3. Logica: ABILITA SE (P è valido e != 0) OPPURE (C'è rotazione 4D)
    bool enable4D = (!isEquation3D) || has4DRotation;

    // 4. --- CERCA IL PULSANTE NELLA STATUS BAR E ABILITALO/DISABILITALO ---
    QPushButton* btn4D = ui->statusbar->findChild<QPushButton*>("btnDock4D");
    if (btn4D) {
        btn4D->setEnabled(true);
    }

    // 5. Uscita forzata se disabilitato mentre attivo.
    // MA non mentre un path anima: all'avvio di un Departure questa funzione viene
    // richiamata prima che il primo tick imposti la rotazione 4D, quindi enable4D
    // potrebbe risultare falso e chiuderebbe il dock 4D da cui si e' avviato il
    // path. I dock si chiudono solo a mano (o quando P viene svuotato a path fermo).
    bool pathActive = pathRunning(CameraPaths::Path4D) ||
                      pathRunning(CameraPaths::Path3D);
    if (!enable4D && ui->dock4D->isVisible() && !pathActive) {
        ui->dock4D->close();
    }
}

void MainWindow::stopPathAnimations()
{
    // Ferma entrambi i percorsi camera (4D + 3D) riportandoli allo stato "fermo".
    // Rispecchia il ramo STOP di onDepartureClicked / onDeparture3DClicked.
    bool changed = false;
    if (pathRunning(CameraPaths::Path4D)) {
        m_paths->stop(CameraPaths::Path4D);
        ui->btnDeparture->setText("DEPARTURE");
        checkPathFields();
        changed = true;
    }
    if (pathRunning(CameraPaths::Path3D)) {
        m_paths->stop(CameraPaths::Path3D);
        ui->btnDeparture3D->setText("DEPARTURE");
        checkPath3DFields();
        changed = true;
    }
    if (changed) {
        if (ui->glWidget) ui->glWidget->setPathAnimating(false);
        updateViewButtonsEnabled();
    }
}

void MainWindow::stopRotationMotion()
{
    // Ferma il moto GO (rotazioni superficie/4D) dell'AMBIENTE, l'unico
    // esclusivo coi path: gli oggetti della scena continuano a ruotare.
    // Rispecchia il ramo "STOP" di onStopClicked, ma non tocca i timer dei path.
    if (ui->glWidget && ui->glWidget->isObjectRotating(0)) {
        ui->glWidget->setObjectRotating(0, false);
        if (ui->btnStart_2 && ui->glWidget->selectedObject() == 0) ui->btnStart_2->setText("GO");
    }
}

void MainWindow::startEnvironmentRotation()
{
    GLWidget *gl = ui->glWidget;
    if (!gl || gl->isObjectRotating(0) || !gl->objectHasRotationSpeed(0)) return;
    // Con l'ambiente selezionato e' il suo GO (onStopClicked, che fa lo stesso
    // e riallinea il suo tasto).
    if (gl->selectedObject() == 0) {
        onStopClicked();
        return;
    }
    stopPathAnimations();   // esclusive coi path, come il GO
    releaseDriveCamera();   // e con la guida libera
    gl->setObjectRotating(0, true);
    m_scene.lastCameraMotion = "rotation";
    m_userStoppedCameraMotion = false;
    refreshPathReshapeButtons();   // la camera non e' piu' di un path
}

void MainWindow::onResetClicked()
{
    runReset(true);
}

void MainWindow::runReset(bool askWhenBoth)
{
    // Con un OGGETTO della scena selezionato il RESET e' suo; con l'ambiente e'
    // di tutta la scena (qui sotto).
    if (ui->glWidget && ui->glWidget->objectCount() > 1 && ui->glWidget->selectedObject() != 0) {
        resetSelectedObject();
        return;
    }
    // LA CAMERA E' DELLA GUIDA LIBERA, accesa o spenta: come col path
    // qui sotto, i moti senza domande, e la camera all'inizio del volo
    // (resetMotions). Prima della scena vuota: un volo in una scena senza
    // oggetti ha comunque da dove ripartire.
    if (driveOwnsCamera()) {
        resetMotions(std::nullopt);
        return;
    }
    // SCENA VUOTA DI NEW: niente da rimettere, e lo si dice come START e
    // Projection (prima non succedeva nulla, senza una parola). Resta il
    // RESET di uno sfondo che si muove: animato (Motions ne azzera
    // l'orologio) o a cielo (View ne rimette la direzione).
    if (isWholeSceneEmpty()
        && !masterActivity().bgAvailable && !masterActivity().volAvailable
        && !(ui->glWidget->isBackgroundTextureEnabled()
             && ui->glWidget->backgroundSkyMode() != GLWidget::BgFixed)) {
        InputValidator::showEmptySceneNotice(this, "Nothing to reset");
        return;
    }
    // Il path che ha la camera si guarda PRIMA di resettare la vista, che da
    // fermo gliela toglie: e' quello che i moti rimettono al punto di partenza.
    const std::optional<CameraPaths::Path> camPath = cameraPath();

    // LA CAMERA E' DI UN PATH, in corsa o fermo (decisione dell'utente,
    // 2026-10-21, con e senza oggetti): il RESET e' quello dei moti, senza
    // domande. Camera al punto di partenza del path, t = 0. View la portava
    // alla vista libera e alla ripartenza il path la riprendeva di colpo dal
    // tempo a cui era arrivato; a path in corsa era spento, e il popup offriva
    // una scelta sola.
    if (camPath) {
        resetMotions(camPath);
        return;
    }

    // Se niente si muove -- ne' rotazioni, ne' path, ne' animazioni in t -- la
    // domanda non ha senso: si rimette tutto (anche l'orientamento girato col
    // mouse). Che cosa si muove lo dice la stessa sede del master (masterActivity).
    const MasterActivity act = masterActivity();
    if (!act.eqAvailable && !act.eqRunning && !act.texAvailable && !act.bgAvailable && !act.volAvailable
        && !act.borderAvailable && !act.cameraAvailable) {
        resetView();
        resetMotions(camPath);
        return;
    }

    // Se una delle due parti non ha niente da rimettere la scelta e' una sola
    // (segnalato dall'utente, 2026-10-21): la camera gia' all'inquadratura
    // d'apertura (un record di rotazioni: gira la superficie, non la camera)
    // -> i moti; i moti gia' all'inizio (dopo un Motions a moti fermi) -> la
    // vista. Il popup solo se tutte e due hanno qualcosa da rimettere.
    const bool viewChanges = viewResetChangesSomething();
    const bool motionsChange = motionsResetChangesSomething();
    if (!viewChanges || !motionsChange) {
        if (viewChanges) resetView();
        if (motionsChange || !viewChanges) resetMotions(camPath);
        return;
    }
    // Senza domanda (il pad): i moti.
    if (!askWhenBoth) {
        resetMotions(camPath);
        return;
    }

    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle("Reset");
    box.setText("What do you want to reset?");
    const bool scene = ui->glWidget && ui->glWidget->objectCount() > 1;
    box.setInformativeText(QString(scene ? "View: camera and zoom (the field of view stays).\n"
                                         : "View: camera, zoom and field of view.\n")
                           + QString("Motions: rotations, camera paths and everything that moves "
                                     "with t go back to the start."));
    QPushButton *viewBtn   = box.addButton("View",    QMessageBox::ActionRole);
    QPushButton *motionBtn = box.addButton("Motions", QMessageBox::ActionRole);
    QPushButton *bothBtn   = box.addButton("Both",    QMessageBox::AcceptRole);
    box.addButton("Cancel", QMessageBox::RejectRole);
    box.setDefaultButton(bothBtn);
    box.exec();

    const QAbstractButton *choice = box.clickedButton();
    if (choice == viewBtn   || choice == bothBtn) resetView();
    if (choice == motionBtn || choice == bothBtn) resetMotions(camPath);
}

void MainWindow::captureStartPose()
{
    if (!ui->glWidget) return;
    m_startFraming     = ui->glWidget->framing();
    m_startCameraPlacement.reset();
    // In modalita' path la vista guarda il bersaglio del path e yaw/pitch
    // grezzi restano quelli di prima: si fotografa la direzione EFFETTIVA, come
    // fa il Save dei record (getEffectiveCameraYaw). Un path che ha gia' fatto
    // il primo passo al momento della foto dava una posa con la posizione del
    // path e la direzione salvata nel file, e il RESET View guardava altrove.
    if (ui->glWidget->isPathFollowing()) {
        m_startFraming.yaw = ui->glWidget->getEffectiveCameraYaw();
        m_startFraming.pitch = ui->glWidget->getEffectiveCameraPitch();
    }
    m_startOrientation = ui->glWidget->orientation();
    m_startSceneRotation = ui->glWidget->sceneRotation();
    m_startFov         = m_scene.fov;
}

std::optional<CameraPaths::Path> MainWindow::cameraPath() const
{
    if (pathRunning(CameraPaths::Path4D)) return CameraPaths::Path4D;
    if (pathRunning(CameraPaths::Path3D)) return CameraPaths::Path3D;
    // La camera della guida libera non e' di un path, anche quando la sua posa
    // passa dalla modalita' path di GLWidget (isPathFollowing).
    if (driveOwnsCamera()) return std::nullopt;
    if (!ui->glWidget || !ui->glWidget->isPathFollowing()) return std::nullopt;
    if (m_scene.lastCameraMotion == QLatin1String("path4D")) return CameraPaths::Path4D;
    if (m_scene.lastCameraMotion == QLatin1String("path3D")) return CameraPaths::Path3D;
    return std::nullopt;
}

// L'inquadratura d'apertura, zoom compreso, anche in una scena. Dal
// 2026-10-21 in una scena teneva la distanza di adesso (decisione
// dell'utente: allontanarsi per inquadrare tutti gli oggetti non si perdeva
// col RESET); il 2026-11-11 l'utente l'ha cambiata: lo zoom dell'ambiente
// non tornava piu', e il popup non usciva perche' View non aveva niente da
// rimettere. Il FOV in una scena resta (resetView).
GLWidget::Framing MainWindow::viewResetFraming() const
{
    return m_startFraming;
}

// Orientamento (3D e angoli 4D) diverso da quello d'apertura.
static bool orientationTurned(const GLWidget::Orientation &a, const GLWidget::Orientation &b)
{
    return std::abs(QQuaternion::dotProduct(a.rotation, b.rotation)) < 0.999999f
           || std::abs(a.omega - b.omega) > 1e-4f || std::abs(a.phi - b.phi) > 1e-4f
           || std::abs(a.psi - b.psi) > 1e-4f;
}

bool MainWindow::viewResetChangesSomething() const
{
    const GLWidget::Framing target = viewResetFraming();
    const GLWidget::Framing now = ui->glWidget->framing();
    auto approxEq = [](float a, float b) { return std::abs(a - b) < 1e-3f; };
    const bool same = (now.cameraPos - target.cameraPos).length() < 1e-3f
                      && approxEq(now.yaw, target.yaw) && approxEq(now.pitch, target.pitch)
                      && approxEq(now.roll, target.roll)
                      && (now.observerPos - target.observerPos).length() < 1e-3f
                      && approxEq(now.crossSectionP, target.crossSectionP)
                      // Il FOV lo rimette solo la superficie sola (resetView).
                      && (ui->glWidget->objectCount() > 1 || approxEq(m_scene.fov, m_startFov));
    if (!same) return true;
    // La camera d'apertura esatta (una scena passata da H3): anche alto e
    // rollio, che a path fermo la Framing non vede.
    if (m_startCameraPlacement && !ui->glWidget->curvedSpace()) {
        const QMatrix4x4 cam = ui->glWidget->cameraPlacement();
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                if (std::abs(cam(i, j) - (*m_startCameraPlacement)(i, j)) > 1e-3f) return true;
    }
    // In H3 e in S3 la camera e' l'isometria di GLWidget: View la riporta a
    // quella d'apertura (resetFraming), zoom compreso.
    if (ui->glWidget->curvedSpace()) {
        const Space4::Matrix &cam = ui->glWidget->curvedCamera();
        const Space4::Matrix start = ui->glWidget->curvedStartCamera();
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                if (std::abs(cam.m[i][j] - start.m[i][j]) > 1e-9) return true;
    }
    return false;
}

bool MainWindow::motionsResetChangesSomething() const
{
    GLWidget *gl = ui->glWidget;
    if (m_paths->time(CameraPaths::Path4D) != 0.0f || m_paths->time(CameraPaths::Path3D) != 0.0f)
        return true;
    const auto turned = orientationTurned;
    // L'ambiente (il RESET della scena si fa con l'ambiente selezionato) e gli oggetti.
    if (turned(gl->objectOrientation(0), m_startOrientation)) return true;
    {
        const GLWidget::SceneRotation now = gl->sceneRotation();
        if (std::abs(QQuaternion::dotProduct(now.rotation, m_startSceneRotation.rotation)) < 0.999999f
            || (now.angles4D - m_startSceneRotation.angles4D).length() > 1e-4f)
            return true;
    }
    for (int k = 1; k < gl->objectCount() && k < int(m_objectSessions.size()); ++k) {
        if (turned(gl->objectOrientation(k), m_objectSessions[k].startOrientation)) return true;
        if (m_objectSessions[k].geoTime != 0.0) return true;
    }
    if (gl->anyClockAdvanced()) return true;
    if (gl->sceneTime() != 0.0f) return true;
    return m_geoTime != 0.0;
}

void MainWindow::resetView()
{
    // Inquadratura d'apertura. Le velocita' e i moti non si toccano. Un path
    // FERMO lascia la camera: si torna alla vista libera (resetFraming spegne
    // la modalita' path).
    // Anche in una SCENA la posa d'apertura intera, zoom compreso (dal
    // 2026-11-11, vedi viewResetFraming); il FOV qui sotto solo con una
    // superficie sola.
    ui->glWidget->resetFraming(viewResetFraming());
    // In R3 la camera d'apertura che la Framing libera non sa dire (una scena
    // passata da H3, switchSceneSpace): esatta.
    if (m_startCameraPlacement && !ui->glWidget->curvedSpace())
        ui->glWidget->setEuclideanCameraPlacement(*m_startCameraPlacement);

    // Un path IN CORSA la camera la tiene: gliela si rimette subito al suo
    // tempo, invece di mostrare la vista libera per un fotogramma fino al
    // prossimo tick. Il resto dell'inquadratura (FOV, e osservatore 4D per il
    // path 3D) torna comunque all'apertura.
    for (CameraPaths::Path p : { CameraPaths::Path4D, CameraPaths::Path3D })
        if (pathRunning(p)) m_paths->applyCameraAt(p, m_paths->time(p));
    // Un path fermo ha lasciato la camera: il tasto MOUSE non ha piu' un path.
    refreshPathReshapeButtons();

    // Il FOV della scena, slider compreso: anche lui e' uno zoom.
    // Il CAMPO VISIVO d'apertura solo con una superficie sola (come dalla
    // 1.4). In una scena il RESET dell'ambiente rimette la posizione della
    // camera e lascia il FOV: quello d'apertura, piu' stretto, lasciava gli
    // oggetti fuori campo (segnalato dall'utente, 2026-10-21).
    if (!ui->glWidget || ui->glWidget->objectCount() <= 1) applyCameraFov(m_startFov);

    // Aggiorna in sicurezza la mesh. useAppliedEquations: il ripristino della
    // vista non e' un Run e non deve applicare equazioni in sospeso.
    checkAndTriggerMeshUpdate(/*useAppliedEquations=*/true);
    updateMasterButtonState();

    // Lo stato 4D appena rimesso diventa il nuovo zero dei campi del dock 4D.
    resetNav4DBaseline();
}

void MainWindow::resetMotions(std::optional<CameraPaths::Path> camPath)
{
    // PATH: t = 0. Uno in corsa riparte da capo e resta su "STOP"; uno fermo
    // resta fermo, e al Departure ripartira' dall'inizio invece che da dove si
    // era fermato (da solo il Departure riprende dal tempo raggiunto).
    m_paths->resetTimes();
    if (!pathRunning(CameraPaths::Path4D)) {
        ui->btnDeparture->setText("DEPARTURE");
        checkPathFields();
    }
    if (!pathRunning(CameraPaths::Path3D)) {
        ui->btnDeparture3D->setText("DEPARTURE");
        checkPath3DFields();
    }

    // ROTAZIONI: posa d'apertura. Le velocita' restano: un GO in corso
    // continua a girare da li'.
    ui->glWidget->resetOrientation(m_startOrientation);
    // E la scena girata con l'ambiente torna con lui.
    if (sceneStarted()) ui->glWidget->setSceneRotation(m_startSceneRotation);
    // In una scena anche gli oggetti, ciascuno alla sua posa d'apertura, e i
    // loro flussi geodetici da capo (l'ambiente e' il selezionato).
    for (int k = 1; k < ui->glWidget->objectCount() && k < int(m_objectSessions.size()); ++k) {
        ObjectSession &s = m_objectSessions[k];
        ui->glWidget->setObjectOrientation(k, s.startOrientation);
        if (s.geoTime != 0.0) {
            s.geoTime = 0.0;
            updateGeodesicObject(k);
        }
    }

    // La camera del path torna al punto di partenza, SUBITO: da fermo
    // resterebbe dov'era fino al Departure (il reset sembrava non fare nulla),
    // in corsa ci arriverebbe al tick dopo. Dopo l'orientamento: il path 4D
    // scrive i propri angoli, come al tick.
    if (camPath) m_paths->applyCameraAt(*camPath, 0.0f);

    // ANIMAZIONI IN t: orologi all'origine (fasce comprese) e flusso geodetico
    // a geoTime 0. I flag di moto non cambiano, quindi master e tasti dei dock
    // restano come sono.
    ui->glWidget->resetAllClocks();
    ui->glWidget->setSceneTime(0.0f);   // la timeline da capo
    // La guida libera: la camera all'inizio del volo registrato.
    if (driveOwnsCamera()) m_drive->applyAt(0.0f);
    m_geoTime = 0.0;

    // Le animazioni in t leggono l'orologio nello shader al prossimo frame; il
    // flusso geodetico invece e' una mesh calcolata sulla CPU al suo geoTime e,
    // da fermo, resterebbe sul fotogramma di prima. useAppliedEquations: non e'
    // un Run, non applica equazioni in sospeso e non avvia un flusso fermo.
    checkAndTriggerMeshUpdate(/*useAppliedEquations=*/true);
    updateMasterButtonState();

    // Gli angoli 4D sono cambiati: nuovo zero dei campi del dock 4D.
    resetNav4DBaseline();
}

void MainWindow::captureObjectStartPose()
{
    GLWidget *gl = ui->glWidget;
    const int k = gl ? gl->selectedObject() : 0;
    if (k <= 0 || k >= int(m_objectSessions.size())) return;
    m_objectSessions[k].startOrientation = gl->orientation();
    m_objectSessions[k].startScale = gl->objectScale();
}

void MainWindow::resetObjectMotions()
{
    GLWidget *gl = ui->glWidget;
    const int k = gl->selectedObject();
    if (k <= 0 || k >= int(m_objectSessions.size())) return;
    // Le velocita' restano: un GO in corso continua a girare da li'.
    gl->resetOrientation(m_objectSessions[k].startOrientation);
    gl->resetObjectClocks(k);
    m_geoTime = 0.0;   // il flusso del selezionato
    checkAndTriggerMeshUpdate(/*useAppliedEquations=*/true);
    updateMasterButtonState();
}

void MainWindow::resetObjectSize()
{
    GLWidget *gl = ui->glWidget;
    const int k = gl->selectedObject();
    if (k <= 0 || k >= int(m_objectSessions.size())) return;
    gl->setObjectScale(m_objectSessions[k].startScale);
    clampHyperbolicObjectScales();
    refreshObjectsUi();
}

bool MainWindow::objectSizeResetChangesSomething() const
{
    GLWidget *gl = ui->glWidget;
    const int k = gl->selectedObject();
    if (k <= 0 || k >= int(m_objectSessions.size())) return false;
    const float start = m_objectSessions[k].startScale;
    return std::abs(gl->objectScale() - start) > 1e-5f * std::max(1.0f, start);
}

bool MainWindow::objectMotionsResetChangesSomething() const
{
    GLWidget *gl = ui->glWidget;
    const int k = gl->selectedObject();
    if (k <= 0 || k >= int(m_objectSessions.size())) return false;
    return orientationTurned(gl->orientation(), m_objectSessions[k].startOrientation)
           || gl->objectClocksAdvanced(k) || m_geoTime != 0.0;
}

// Come il RESET della scena (onResetClicked): se una delle due parti non ha
// niente da rimettere si fa l'altra senza chiedere; il popup solo se tutte e
// due hanno qualcosa. Senza niente da rimettere, i moti (non cambiano nulla).
void MainWindow::resetSelectedObject()
{
    const bool sizeChanges = objectSizeResetChangesSomething();
    const bool motionsChange = objectMotionsResetChangesSomething();
    if (!sizeChanges || !motionsChange) {
        if (sizeChanges) resetObjectSize();
        else resetObjectMotions();
        return;
    }

    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle("Reset");
    box.setText("What do you want to reset in this object?");
    box.setInformativeText("Size: the size it opened with (its position stays).\n"
                           "Motions: its rotations and everything of it that moves with t go back to the start.");
    QPushButton *sizeBtn   = box.addButton("Size",    QMessageBox::ActionRole);
    QPushButton *motionBtn = box.addButton("Motions", QMessageBox::ActionRole);
    QPushButton *bothBtn   = box.addButton("Both",    QMessageBox::AcceptRole);
    box.addButton("Cancel", QMessageBox::RejectRole);
    box.setDefaultButton(bothBtn);
    box.exec();

    const QAbstractButton *choice = box.clickedButton();
    if (choice == sizeBtn   || choice == bothBtn) resetObjectSize();
    if (choice == motionBtn || choice == bothBtn) resetObjectMotions();
}

void MainWindow::onNavTimerTick()
{
    stepNavActions(activeNavActions);
}

void MainWindow::stepNavActions(const QSet<int> &actions)
{
    if (actions.isEmpty()) return;

    // Stato 4D PRIMA degli scatti di questo tick. La differenza col dopo e'
    // quanto hanno prodotto i tasti -- e solo loro, perche' fra queste due
    // righe non gira nient'altro: le rotazioni automatiche avanzano nel tick di
    // rotationTimer, il path nel suo. E' il motivo per cui la misura si prende
    // qui e non in updateNav4DReadout, dove i due contributi sarebbero gia'
    // sommati e indistinguibili.
    const QVector4D obsBefore = ui->glWidget->observerPos();
    const float csPBefore   = ui->glWidget->crossSectionP();
    const float omegaBefore = ui->glWidget->getOmega();
    const float phiBefore   = ui->glWidget->getPhi();
    const float psiBefore   = ui->glWidget->getPsi();

    for (int action : actions) {
        ui->glWidget->virtualMove(static_cast<GLWidget::MoveDir>(action), pathSpeed3D(), pathSpeed4D());
    }

    m_nav4DDeltaObs   += ui->glWidget->observerPos() - obsBefore;
    m_nav4DDeltaCsP   += ui->glWidget->crossSectionP() - csPBefore;
    m_nav4DDeltaOmega += ui->glWidget->getOmega() - omegaBefore;
    m_nav4DDeltaPhi   += ui->glWidget->getPhi()   - phiBefore;
    m_nav4DDeltaPsi   += ui->glWidget->getPsi()   - psiBefore;

    updateNav4DReadout();

    // useAppliedEquations: navigare non e' un Run.
    checkAndTriggerMeshUpdate(/*useAppliedEquations=*/true);
}

// Readout numerico dei tasti a scatto del dock 4D: i tasti non davano alcun
// riscontro, quindi dopo qualche click non c'era modo di sapere il valore
// corrente ne' di tornare a una posizione nota.
//
// IL DOCK SERVE DUE MODALITA' CON SEMANTICHE DIVERSE, e le label devono seguire
// quella attiva, non una sola delle due:
//  - PARAMETRICO: X/Y/Z/P muovono l'OSSERVATORE 4D (m_observerPos, che il ramo
//    parametrico legge davvero). Nota che la sua W parte da 4.0, non da 0: e'
//    la distanza di default della camera 4D, e mostrare "0.00" li' sarebbe una
//    bugia.
//  - RAY MARCHING: X/Y/Z sono spenti (scriverebbero uno stato che il template
//    del marcher non legge, vedi updateRenderState) e P muove invece la QUOTA
//    DEL PIANO DI SEZIONE (m_crossSectionP). Le label X/Y/Z mostrano percio'
//    un trattino: il valore esiste nel motore ma non descrive nulla di cio' che
//    si vede, e un numero che non cambia mai premendo il tasto confonde.
// Omega/Phi/Psi sono gli stessi angoli nei due modi, quindi non si ramificano.
void MainWindow::updateNav4DReadout()
{
    if (!ui->glWidget) return;

    const bool isImplicitMode = (implicitMode());

    // Il segno si mostra esplicitamente ('+' incluso) perche' un delta senza
    // segno si confonde con una posizione.
    auto fmt = [](float v) {
        // -0.00 e' matematicamente corretto ma si legge come un errore.
        if (qAbs(v) < 0.005f) v = 0.0f;
        return QString::asprintf("%+.2f", v);
    };

    if (ui->lblXVal4D) ui->lblXVal4D->setText(fmt(m_nav4DDeltaObs.x()));
    if (ui->lblYVal4D) ui->lblYVal4D->setText(fmt(m_nav4DDeltaObs.y()));
    if (ui->lblZVal4D) ui->lblZVal4D->setText(fmt(m_nav4DDeltaObs.z()));

    // P: quota della sezione in Ray Marching, quarta coordinata (distanza) della
    // camera 4D in parametrico. Due grandezze distinte, due accumulatori: lo
    // stesso tasto muove l'una o l'altra secondo il modo, e passando da un modo
    // all'altro il campo deve mostrare gli scatti dati IN QUEL modo.
    if (ui->lblPVal4D)
        ui->lblPVal4D->setText(fmt(isImplicitMode ? m_nav4DDeltaCsP
                                                  : m_nav4DDeltaObs.w()));

    if (ui->lblOmegaVal4D) ui->lblOmegaVal4D->setText(fmt(m_nav4DDeltaOmega));
    if (ui->lblPhiVal4D)   ui->lblPhiVal4D->setText(fmt(m_nav4DDeltaPhi));
    if (ui->lblPsiVal4D)   ui->lblPsiVal4D->setText(fmt(m_nav4DDeltaPsi));
}

// Azzera il conto degli scatti: il dock torna a sette "+0.00" qualunque sia lo
// stato reale del motore. E' il comportamento voluto anche sui preset, dove
// l'inquadratura salvata e' il punto da cui l'utente inizia a muoversi.
// (Il nome parla ancora di "baseline" per continuita' coi ~4 punti che la
// chiamano -- cambio scena, load di superfici e record, tasto RESET.)
void MainWindow::resetNav4DBaseline()
{
    if (!ui->glWidget) return;
    m_nav4DDeltaObs   = QVector4D(0.0f, 0.0f, 0.0f, 0.0f);
    m_nav4DDeltaCsP   = 0.0f;
    m_nav4DDeltaOmega = 0.0f;
    m_nav4DDeltaPhi   = 0.0f;
    m_nav4DDeltaPsi   = 0.0f;
    updateNav4DReadout();
}

void MainWindow::commitPathFieldOnEnter(const QString& fieldName)
{
    // Invio su un campo path a moto ATTIVO: ricompila le equazioni al volo,
    // cosi' una costante (o qualunque modifica all'espressione) entra subito
    // senza fermare e far ripartire il path. I VALORI delle costanti sono gia' live
    // (m_pathSymbolTable le lega per riferimento, vedi SurfaceEngine).
    // NB: chiamata dai filtri tastiera (desktop e mobile), che consumano il
    // Return prima che i QLineEdit possano emettere returnPressed.
    //
    // CAMPI SVUOTATI: l'Invio FERMA il path invece di ricompilarlo. Cancellare
    // tutti i campi e confermare e' il modo naturale di dire "basta": senza
    // questo ramo il path continuava a correre sull'ultima compilazione valida,
    // con il tasto su STOP e il master su Stop, su una definizione che a schermo
    // non esisteva piu'. Si passa da onDeparture*Clicked a timer ATTIVO, cioe'
    // dal suo ramo di arresto: ferma il timer, riporta il tasto a DEPARTURE e
    // riallinea Departure (che ora si spegne, campi vuoti) e master (che torna
    // su Start). Rifare quei passaggi a mano qui significherebbe due copie che
    // divergono al primo cambiamento.
    // PATH FERMO e campi validi: l'Invio AVVIA, come il tasto. Scritta
    // un'equazione, confermarla e vederla partire e' il gesto naturale, e ora
    // che basta una coordinata sola il giro "scrivo, poi vado col mouse sul
    // tasto" e' quasi sempre superfluo.
    // Si passa da onDeparture*Clicked a timer INATTIVO, cioe' dal suo ramo di
    // avvio: compila (e in caso d'errore non parte, col suo popup), applica la
    // mutua esclusivita' con l'altro path e col moto GO, fa l'handoff di camera
    // 3D<->4D, porta il tasto su STOP e il master su Stop. Tutte cose che
    // rifatte qui a mano sarebbero una seconda copia destinata a divergere.
    //
    // Riassunto dei tre casi, per lato:
    //   campi vuoti + path in corsa -> ferma      (ramo STOP)
    //   campi validi + path in corsa -> ricompila al volo
    //   campi validi + path fermo    -> avvia     (ramo DEPARTURE)
    //   campi vuoti  + path fermo    -> niente
    // Con un oggetto selezionato i campi sono il suo path, che ha la sua regola.
    if (pathFieldsShowObject()) {
        applyObjectPathFromDock(fieldName.endsWith("_P3D") ? SurfaceEngine::ObjectPath3D
                                                           : SurfaceEngine::ObjectPath4D);
        return;
    }
    if (fieldName.endsWith("_P3D")) {
        if (!m_paths) return;
        if (pathRunning(CameraPaths::Path3D)) {
            if (!hasPath3DInput()) onDeparture3DClicked();
            else                   compilePath3DFromFields();
        } else if (hasPath3DInput()) {
            onDeparture3DClicked();
        }
    } else {
        if (!m_paths) return;
        if (pathRunning(CameraPaths::Path4D)) {
            if (!hasPath4DInput()) onDepartureClicked();
            else {
                // Un salto della traiettoria, se il testo e' cambiato davvero:
                // la camera prende l'alto della traiettoria nuova.
                const QStringList before = m_compiledPath4D;
                if (compilePath4DFromFields() && m_compiledPath4D != before) ui->glWidget->markPathUpJump();
            }
        } else if (hasPath4DInput()) {
            onDepartureClicked();
        }
    }
}

bool MainWindow::compilePath4DFromFields()
{
    // Pulizia input (campo vuoto = "0", virgola decimale tollerata)
    auto getSafeEq = [this](QLineEdit* line) {
        QString t = lineText(line).trimmed();
        if (t.isEmpty()) return QString("0");
        return t.replace(",", ".");
    };

    QString eqX = getSafeEq(ui->lineX_P);
    QString eqY = getSafeEq(ui->lineY_P);
    QString eqZ = getSafeEq(ui->lineZ_P);
    QString eqP = getSafeEq(ui->lineP_P);

    // Opzionali
    QString eqAlpha = getSafeEq(ui->lineAlpha_P);
    QString eqBeta  = getSafeEq(ui->lineBeta_P);
    QString eqGamma = getSafeEq(ui->lineGamma_P);

    bool syntaxWarned = false;
    if (!InputValidator::validateFieldList(this, {
        {"X(t)", eqX},
        {"Y(t)", eqY},
        {"Z(t)", eqZ},
        {"W(t)", eqP},
        {"Alpha(t)", eqAlpha},
        {"Beta(t)", eqBeta},
        {"Gamma(t)", eqGamma}
    }, &syntaxWarned)) {
        return false;
    }

    bool ok = ui->glWidget->environmentEngine()->compilePathEquations(eqX, eqY, eqZ, eqP, eqAlpha, eqBeta, eqGamma);
    if (!ok) {
        // Niente secondo popup se un warning di sintassi e' gia' comparso (stesso errore).
        if (!syntaxWarned)
            QMessageBox::warning(this, "Error", "Path 4D compilation error .\nCheck the syntax.");
        return false;
    }
    m_compiledPath4D = { eqX, eqY, eqZ, eqP, eqAlpha, eqBeta, eqGamma };
    // Il path compilato e' a schermo: le costanti che usa si sbloccano ora
    // (con modifiche in sospeso lo slider aspetta che sia applicato).
    updateConstantsUIState();
    refreshPathFieldMarks();   // applicato: via il bordo "non applicato"
    return true;
}

bool MainWindow::compilePath3DFromFields()
{
    auto getSafeEq = [this](QLineEdit* line) {
        QString t = lineText(line).trimmed();
        if (t.isEmpty()) return QString("0");
        return t.replace(",", ".");
    };

    QString eqX = getSafeEq(ui->lineX_P3D);
    QString eqY = getSafeEq(ui->lineY_P3D);
    QString eqZ = getSafeEq(ui->lineZ_P3D);
    QString eqR = getSafeEq(ui->lineR_P3D);

    bool syntaxWarned = false;
    if (!InputValidator::validateFieldList(this, {
        {"X(t)", eqX},
        {"Y(t)", eqY},
        {"Z(t)", eqZ},
        {"Roll(t)", eqR}
    }, &syntaxWarned)) {
        return false;
    }

    bool ok = ui->glWidget->environmentEngine()->compilePath3DEquations(eqX, eqY, eqZ, eqR);
    if (!ok) {
        // Niente secondo popup se l'utente e' gia' stato avvisato da un warning di
        // sintassi (es. operatori consecutivi): sarebbe lo stesso errore due volte.
        if (!syntaxWarned)
            QMessageBox::warning(this, "Error", "3D path compilation error.\nCheck the syntax.");
        return false;
    }
    // Come per il path 4D: le sue costanti si sbloccano a path applicato.
    updateConstantsUIState();
    refreshPathFieldMarks();   // applicato: via il bordo "non applicato"
    return true;
}

// =============================================================================
// LA TRAIETTORIA DEI PATH MODELLATA COL MOUSE (pathreshape.h)
// =============================================================================

void MainWindow::setupPathReshape()
{
    // LA SECONDA RIGA DEI TASTI DEL PATH, sotto View e Departure: MOUSE sotto
    // View, RESET sotto Departure, nelle stesse colonne.
    const auto secondRow = [](QPushButton *view, QPushButton *departure, const QString &suffix,
                                  QPushButton **mouseOut, QPushButton **resetOut) {
        QWidget *panel = departure->parentWidget();
        auto *mouse = new QPushButton(QStringLiteral("MOUSE: SCENE"), panel);
        mouse->setObjectName(QStringLiteral("btnPathMouse") + suffix);
        mouse->setCheckable(true);
        mouse->setEnabled(false);
        mouse->setToolTip(QStringLiteral(
            "What the mouse does in the view while the path is stopped.\n"
            "SCENE: it turns and zooms the scene, as always.\n"
            "PATH: it changes this path: drag to turn it (Shift: toward W, path 4D), "
            "right-drag to move it, scroll to resize it.\n"
            "While the path runs the mouse always changes it; STOP goes back to SCENE."));
        auto *reset = new QPushButton(QStringLiteral("RESET"), panel);
        reset->setObjectName(QStringLiteral("btnPathReset") + suffix);
        reset->setEnabled(false);
        reset->setToolTip(QStringLiteral("Back to the path as it was written before the mouse changed it."));
        *mouseOut = mouse;
        *resetOut = reset;
        auto *grid = qobject_cast<QGridLayout *>(panel->layout());
        const int viewIndex = grid ? grid->indexOf(view) : -1;
        const int departureIndex = grid ? grid->indexOf(departure) : -1;
        if (viewIndex < 0 || departureIndex < 0) return;
        int vr = 0, vc = 0, vrs = 1, vcs = 1, dr = 0, dc = 0, drs = 1, dcs = 1;
        grid->getItemPosition(viewIndex, &vr, &vc, &vrs, &vcs);
        grid->getItemPosition(departureIndex, &dr, &dc, &drs, &dcs);
        // La riga subito sotto, se e' libera; altrimenti in fondo.
        int row = std::max(vr + vrs, dr + drs);
        for (int c = 0; c < grid->columnCount(); ++c)
            if (grid->itemAtPosition(row, c)) { row = grid->rowCount(); break; }
        grid->addWidget(mouse, row, vc, 1, vcs);
        grid->addWidget(reset, row, dc, 1, dcs);
        // Il tasto MOUSE si allarga come il View sopra di lui.
        mouse->setSizePolicy(view->sizePolicy());
    };
    secondRow(ui->pushView3D, ui->btnDeparture3D, QStringLiteral("3D"), &m_btnPathMouse3D, &m_btnPathReset3D);
    secondRow(ui->pushView, ui->btnDeparture, QStringLiteral("4D"), &m_btnPathMouse4D, &m_btnPathReset4D);
    connect(m_btnPathReset3D, &QPushButton::clicked, this, [this] { resetPathReshape(CameraPaths::Path3D); });
    connect(m_btnPathReset4D, &QPushButton::clicked, this, [this] { resetPathReshape(CameraPaths::Path4D); });
    for (QPushButton *mouse : { m_btnPathMouse3D, m_btnPathMouse4D }) {
        connect(mouse, &QPushButton::clicked, this, [this](bool on) {
            m_mouseShapesPath = on;
            refreshPathReshapeButtons();
        });
    }

    ui->glWidget->setPathReshapeGate([this] { return pathReshapeAllowed(); });
    connect(ui->glWidget, &GLWidget::pathReshapeRequested, this, &MainWindow::onPathReshapeGesture);
}

bool MainWindow::pathReshapeAllowed() const
{
    // Niente durante il REC: il loop non va in tempo reale e legge gli eventi
    // ogni 5 fotogrammi, quindi un gesto entrerebbe nel video a scatti e con
    // una durata diversa dalla sua. La traiettoria si modella prima: il REC
    // la legge dai campi.
    return m_mouseShapesPath && !m_isRecording && !pathFieldsShowObject() && cameraPath().has_value();
}

QList<QString *> MainWindow::pathReshapeSlots(CameraPaths::Path p)
{
    if (p == CameraPaths::Path4D)
        return { &m_scene.path.x, &m_scene.path.y, &m_scene.path.z, &m_scene.path.p };
    return { &m_scene.path.x3D, &m_scene.path.y3D, &m_scene.path.z3D };
}

QStringList MainWindow::pathReshapeFields(CameraPaths::Path p)
{
    QStringList fields;
    for (const QString *text : pathReshapeSlots(p)) fields << *text;
    return fields;
}

bool MainWindow::pathScreenAxes(CameraPaths::Path p, PathAxes *axes)
{
    GLWidget *gl = ui->glWidget;
    QMatrix4x4 placement;
    if (p == CameraPaths::Path3D) {
        // La posa grezza: gli assi sono gia' nelle coordinate dei campi, anche
        // col path attorno a un oggetto (vedi GLWidget::rawPathPlacement).
        if (!gl->rawPathPlacement(&placement)) return false;
        axes->right = QVector4D(placement.column(0).toVector3D(), 0.0f);
        axes->up    = QVector4D(placement.column(1).toVector3D(), 0.0f);
        axes->back  = QVector4D(placement.column(2).toVector3D(), 0.0f);
        axes->ana   = QVector4D();
    } else {
        // Il path 4D porta la camera nello spazio della superficie ruotata
        // (CameraPaths::applyCamera4DAt) e lo schermo e' la proiezione di quello
        // spazio: i suoi assi tornano alle coordinate delle equazioni con la
        // rotazione inversa.
        placement = gl->cameraPlacement();
        const float omega = gl->environmentOmega(), phi = gl->environmentPhi(), psi = gl->environmentPsi();
        const auto toEquations = [&](const QVector3D &v) {
            return CameraPaths::environmentRotation4D(QVector4D(v, 0.0f), omega, phi, psi, /*inverse=*/true)
                .toVector3D();
        };
        // I CAMPI PRIMA DELLO SCHERMO: con l'ambiente girato in 4D (angoli del
        // preset, del moto GO, compensazioni di beta e gamma) le direzioni dello
        // schermo hanno una parte in W, e un trascinamento senza Maiuscole
        // cambiava anche il campo W. Senza Maiuscole si gira solo in X, Y, Z:
        // gli assi dello schermo ristretti a X, Y, Z e rifatti ortonormali
        // (prima "indietro", la direzione del centro; poi il lato; l'alto e'
        // il terzo). W e' quello dei campi.
        QVector3D back = toEquations(placement.column(2).toVector3D());
        QVector3D right = toEquations(placement.column(0).toVector3D());
        const QVector3D up0 = toEquations(placement.column(1).toVector3D());
        if (back.lengthSquared() < 1e-6f) back = QVector3D::crossProduct(right, up0);
        if (back.lengthSquared() < 1e-6f) return false;
        back.normalize();
        right -= back * QVector3D::dotProduct(right, back);
        if (right.lengthSquared() < 1e-6f) right = QVector3D::crossProduct(up0, back);
        if (right.lengthSquared() < 1e-6f) return false;
        right.normalize();
        const QVector3D up = QVector3D::crossProduct(back, right);   // lato x alto = indietro
        axes->right = QVector4D(right, 0.0f);
        axes->up    = QVector4D(up, 0.0f);
        axes->back  = QVector4D(back, 0.0f);
        axes->ana   = QVector4D(0.0f, 0.0f, 0.0f, 1.0f);
    }
    for (const QVector4D &axis : { axes->right, axes->up, axes->back }) {
        if (!std::isfinite(axis.lengthSquared()) || std::abs(axis.lengthSquared() - 1.0f) > 1e-3f) return false;
    }
    // Un pixel alla distanza della camera dal centro delle equazioni: lo
    // spostamento li' segue il puntatore.
    const float distance = std::max(placement.column(3).toVector3D().length(), 0.5f);
    const float halfFov = qDegreesToRadians(gl->cameraFov()) * 0.5f;
    axes->pixel = 2.0f * distance * std::tan(halfFov) / float(std::max(1, gl->height()));
    return true;
}

void MainWindow::onPathReshapeGesture(int gesture, float dx, float dy)
{
    if (!pathReshapeAllowed()) return;
    const CameraPaths::Path p = *cameraPath();
    // A path fermo la camera torna sulla posa del path al suo t (lo zoom a
    // path fermo la sposta), cosi' gli assi sono quelli della traiettoria.
    if (!pathRunning(p)) m_paths->applyCameraAt(p, m_paths->time(p));
    PathAxes axes;
    if (!pathScreenAxes(p, &axes)) return;
    PathReshape &shape = pathReshape(p);
    // Il primo gesto, o il primo dopo che i campi sono cambiati per altre vie:
    // i campi di ora sono gli originali da cui ricomporre e a cui torna RESET.
    const QStringList fields = pathReshapeFields(p);
    if (!shape.matches(fields)) shape.begin(fields);

    // LA TRAIETTORIA GIRA ATTORNO AL CENTRO DELLE EQUAZIONI, sugli assi dello
    // schermo: trascinando a destra la camera va a sinistra, in giu' sale. Con
    // la camera che guarda il centro (vista Center) la scena segue il
    // puntatore, come trascinando la superficie a path fermo. Stessa
    // sensibilita' (0.3 gradi per pixel, InputHandler).
    const double perPixel = qDegreesToRadians(0.3);
    switch (gesture) {
    case GLWidget::ReshapeRotateW:
        if (p == CameraPaths::Path4D) {
            shape.rotate(axes.right, axes.ana, dx * perPixel);
            shape.rotate(axes.up, axes.ana, -dy * perPixel);
            break;
        }
        [[fallthrough]];   // il path 3D non ha W: la rotazione di sempre
    case GLWidget::ReshapeRotate:
        shape.rotate(axes.right, axes.back, dx * perPixel);
        shape.rotate(axes.back, axes.up, dy * perPixel);
        break;
    case GLWidget::ReshapeTranslate:
        shape.translate((axes.up * dy - axes.right * dx) * axes.pixel);
        break;
    case GLWidget::ReshapeScale:
        // Rotella in avanti (delta positivo) = piu' vicino, come lo zoom a path
        // fermo: la traiettoria si stringe verso il centro, ~6% a scatto.
        shape.scale(std::exp(-double(dy) * 0.0005));
        break;
    default:
        return;
    }
    writePathReshapeTexts(p, shape.compose());
}

void MainWindow::writePathReshapeTexts(CameraPaths::Path p, const QStringList &texts)
{
    const QList<QString *> targets = pathReshapeSlots(p);
    const auto table = lineFieldTable();
    for (int i = 0; i < targets.size() && i < texts.size(); ++i) {
        if (*targets[i] == texts[i]) continue;
        setLineText(*targets[i], texts[i]);
        // L'inizio di un'espressione lunga, come showPathFields.
        for (const auto &f : table)
            if (f.second == targets[i] && f.first) f.first->setCursorPosition(0);
    }
    // Se la camera e' di questo path entra subito, con la stessa compilazione
    // dell'Invio (commitPathFieldOnEnter): in corsa la prende il prossimo
    // tick; fermo, la camera va sulla traiettoria nuova allo stesso t, come la
    // sposta il cursore del tempo. Altrimenti la compila il prossimo Departure.
    if (cameraPath() == p) {
        const bool ok = (p == CameraPaths::Path4D) ? compilePath4DFromFields() : compilePath3DFromFields();
        // Non dovrebbe succedere (gli originali si compilavano): si torna a loro.
        if (!ok && pathReshape(p).active()) {
            const QStringList originals = pathReshape(p).originals();
            pathReshape(p).forget();
            writePathReshapeTexts(p, originals);
            return;
        }
        if (ok && !pathRunning(p)) m_paths->applyCameraAt(p, m_paths->time(p));
    }
    if (p == CameraPaths::Path4D) checkPathFields();
    else checkPath3DFields();
    updateMasterButtonState();
}

void MainWindow::resetPathReshape(CameraPaths::Path p)
{
    PathReshape &shape = pathReshape(p);
    if (!shape.matches(pathReshapeFields(p))) {
        shape.forget();
        refreshPathReshapeButtons();
        return;
    }
    const QStringList originals = shape.originals();
    shape.forget();
    // Un salto della traiettoria (il mouse la cambia invece a piccoli passi).
    if (p == CameraPaths::Path4D) ui->glWidget->markPathUpJump();
    writePathReshapeTexts(p, originals);
}

void MainWindow::forgetPathReshapes()
{
    m_reshape3D.forget();
    m_reshape4D.forget();
    m_mouseShapesPath = false;
    refreshPathReshapeButtons();
}

void MainWindow::refreshPathReshapeButtons()
{
    // A path in corsa il mouse e' sempre PATH: SCENE non farebbe nulla (la
    // camera e' del path), quindi il tasto e' spento. Lo Stop torna a SCENE
    // (chiamata a ogni avvio e stop, da updateViewButtonsEnabled); a path
    // fermo decide il tasto. Senza un path con la camera non c'e' niente da
    // modellare.
    const bool running = pathRunning(CameraPaths::Path3D) || pathRunning(CameraPaths::Path4D);
    if (running) m_mouseShapesPath = true;
    else if (m_reshapeSawRunning) m_mouseShapesPath = false;   // lo Stop
    m_reshapeSawRunning = running;
    const std::optional<CameraPaths::Path> camera = cameraPath();
    if (!camera) m_mouseShapesPath = false;
    const bool environment = !pathFieldsShowObject();
    for (CameraPaths::Path p : { CameraPaths::Path3D, CameraPaths::Path4D }) {
        PathReshape &shape = pathReshape(p);
        // I campi dell'ambiente stanno nello stato anche con un oggetto
        // selezionato: una modifica che non c'e' piu' si dimentica comunque.
        if (shape.active() && !shape.matches(pathReshapeFields(p))) shape.forget();
        QPushButton *reset = (p == CameraPaths::Path4D) ? m_btnPathReset4D : m_btnPathReset3D;
        if (reset) reset->setEnabled(environment && !m_isRecording && shape.active());
        QPushButton *mouse = (p == CameraPaths::Path4D) ? m_btnPathMouse4D : m_btnPathMouse3D;
        if (!mouse) continue;
        const bool usable = environment && !m_isRecording && camera == p;
        const bool shaping = usable && m_mouseShapesPath;
        mouse->setEnabled(usable && !running);
        const QSignalBlocker blocker(mouse);
        mouse->setChecked(shaping);
        mouse->setText(shaping ? QStringLiteral("MOUSE: PATH") : QStringLiteral("MOUSE: SCENE"));
    }
}

void MainWindow::onDepartureClicked()
{
    // NB: funziona anche DURANTE il REC — i timer restano attivi (tick no-op)
    // e il loop legge lo stato vivo a ogni frame (vedi CameraPaths::tick).

    // CASO 1: VOGLIAMO FERMARE
    if (pathRunning(CameraPaths::Path4D)) {
        m_paths->stop(CameraPaths::Path4D);
        m_userStoppedCameraMotion = true;
        if (ui->glWidget) ui->glWidget->setPathAnimating(false);
        updateViewButtonsEnabled();
        ui->btnDeparture->setText("DEPARTURE");
        checkPathFields();
        updateMasterButtonState();
        return;
    }

    // CASO 2: VOGLIAMO PARTIRE
    // Mutua esclusivita': fermiamo il percorso 3D e il moto GO se attivi.
    // Se stiamo SUBENTRANDO al path 3D, la camera fa l'handoff (scivolata
    // continua invece del teletrasporto): vedi GLWidget::beginPathHandoff.
    const bool handoffFrom3D = pathRunning(CameraPaths::Path3D);
    if (pathRunning(CameraPaths::Path3D)) {
        m_paths->stop(CameraPaths::Path3D);
        ui->btnDeparture3D->setText("DEPARTURE");
    }
    stopRotationMotion();

    const QStringList compiledBefore = m_compiledPath4D;
    if (!compilePath4DFromFields()) {
        return; // Errore matematico o di compilazione: niente avvio
    }
    // Il path prende la camera: la guida libera e il suo volo se ne vanno
    // (dopo la compilazione: un path che non parte non costa il volo).
    releaseDriveCamera();
    // Equazioni cambiate da fermo: un salto, la camera prende l'alto della
    // traiettoria nuova. Le stesse di prima: si riparte continui.
    if (m_compiledPath4D != compiledBefore) ui->glWidget->markPathUpJump();

    // Base 4D per le compensazioni del tick (vedi CameraPaths::captureBase4D):
    // con le equazioni APPENA compilate qui sopra.
    m_paths->captureBase4D();

    if (handoffFrom3D && ui->glWidget) ui->glWidget->beginPathHandoff();

    if (m_pathOutOfStep && !m_isRecording && ui->glWidget) seekPathTo(CameraPaths::Path4D, ui->glWidget->sceneTime());
    m_paths->start(CameraPaths::Path4D);
    m_scene.lastCameraMotion = "path4D";
    m_userStoppedCameraMotion = false;
    if (ui->glWidget) {
        ui->glWidget->setPathAnimating(true);
        // Solo il PRIMO Departure della sessione azzera la rotazione di default
        // (se non ruotata a mano); dai successivi si conserva l'orientamento
        // accumulato (es. dal moto GO), senza reset nel cambio di modalita'.
        if (m_paths->takeFirstStart()) ui->glWidget->neutralizeDefaultRotationForPath();
    }
    updateViewButtonsEnabled();
    ui->btnDeparture->setText("STOP");

    updateMasterButtonState();
    update4DButtonState();   // riallinea i controlli 4D dopo l'eventuale stop del moto GO
}

// UNA COORDINATA BASTA, MA DEVE ESSERE UNA COORDINATA.
// Un path con la sola X e' legittimo: gli altri assi valgono 0 (campo vuoto ->
// "0", vedi compilePath4DFromFields) e il moto corre lungo un asse solo, che e'
// il caso piu' semplice da scrivere a mano. La vecchia soglia >=2 lo negava
// senza dire perche'.
//
// Gli ANGOLI (Alpha/Beta/Gamma) non contano ai fini dell'accensione. Da soli
// lasciano X=Y=Z=P=0: la camera resta ferma nell'ORIGINE, che e' anche il punto
// guardato -- in Center View il target e' (0,0,0), in Tangent View e' la
// posizione a t+delta, cioe' ancora l'origine. Direzione di vista nulla, matrice
// di vista degenere: a schermo la superficie sembra sparita, mentre in realta'
// si e' dentro di essa senza una direzione in cui guardare. Un orientamento non
// definisce un percorso; serve qualcosa che muova il PUNTO.
bool MainWindow::hasPath4DInput() const
{
    int filled = 0;
    if (!m_scene.path.x.trimmed().isEmpty()) filled++;
    if (!m_scene.path.y.trimmed().isEmpty()) filled++;
    if (!m_scene.path.z.trimmed().isEmpty()) filled++;
    if (!m_scene.path.p.trimmed().isEmpty()) filled++;

    return filled >= 1;
}

void MainWindow::checkPathFields()
{
    // I timer nascono a META' del costruttore (~3986), ma updateRenderState --
    // che ora chiama questa funzione -- e' raggiungibile gia' da prima: senza
    // questa guardia l'app crashava all'avvio sul primo isActive().
    // updateViewButtonsEnabled si protegge gia' da se'.
    if (!m_paths || !ui->btnDeparture) return;

    if (pathFieldsShowObject()) {
        refreshPathControls();
        updateViewButtonsEnabled();
        return;
    }
    if (pathRunning(CameraPaths::Path4D)) {
        ui->btnDeparture->setEnabled(true);
    } else {
        ui->btnDeparture->setEnabled(hasPath4DInput());
    }
    updateViewButtonsEnabled();
}

void MainWindow::onDeparture3DClicked()
{
    // NB: funziona anche DURANTE il REC — i timer restano attivi (tick no-op)
    // e il loop legge lo stato vivo a ogni frame (vedi CameraPaths::tick).

    // CASO 1: STOP
    if (pathRunning(CameraPaths::Path3D)) {
        m_paths->stop(CameraPaths::Path3D);
        m_userStoppedCameraMotion = true;
        if (ui->glWidget) ui->glWidget->setPathAnimating(false);
        updateViewButtonsEnabled();
        ui->btnDeparture3D->setText("DEPARTURE");
        checkPath3DFields();
        updateMasterButtonState();
        return;
    }

    // CASO 2: START
    // Mutua esclusivita': fermiamo il percorso 4D e il moto GO se attivi.
    // Se stiamo SUBENTRANDO al path 4D, la camera fa l'handoff (scivolata
    // continua invece del teletrasporto): vedi GLWidget::beginPathHandoff.
    const bool handoffFrom4D = pathRunning(CameraPaths::Path4D);
    if (pathRunning(CameraPaths::Path4D)) {
        m_paths->stop(CameraPaths::Path4D);
        ui->btnDeparture->setText("DEPARTURE");
    }
    stopRotationMotion();

    if (!compilePath3DFromFields()) {
        return; // Errore matematico o di compilazione: niente avvio
    }
    // Come nel path 4D: la guida libera se ne va a path compilato.
    releaseDriveCamera();

    if (handoffFrom4D && ui->glWidget) ui->glWidget->beginPathHandoff();

    if (m_pathOutOfStep && !m_isRecording && ui->glWidget) seekPathTo(CameraPaths::Path3D, ui->glWidget->sceneTime());
    m_paths->start(CameraPaths::Path3D);
    m_scene.lastCameraMotion = "path3D";
    m_userStoppedCameraMotion = false;
    if (ui->glWidget) {
        ui->glWidget->setPathAnimating(true);
        // Solo il PRIMO Departure della sessione azzera la rotazione di default
        // (se non ruotata a mano); dai successivi si conserva l'orientamento
        // accumulato (es. dal moto GO), senza reset nel cambio di modalita'.
        if (m_paths->takeFirstStart()) ui->glWidget->neutralizeDefaultRotationForPath();
    }
    updateViewButtonsEnabled();
    ui->btnDeparture3D->setText("STOP");

    updateMasterButtonState();
    update4DButtonState();   // riallinea i controlli 4D dopo l'eventuale stop del moto GO
}

// Una coordinata basta, e R(t) non e' una coordinata: e' il ROLLIO, che ruota
// attorno alla direzione di vista. Col solo R la camera resta nell'origine a
// guardare l'origine, e il rollio non ha nemmeno un asse su cui agire -- vedi
// la nota estesa su hasPath4DInput.
bool MainWindow::hasPath3DInput() const
{
    int filled = 0;
    if (!m_scene.path.x3D.trimmed().isEmpty()) filled++;
    if (!m_scene.path.y3D.trimmed().isEmpty()) filled++;
    if (!m_scene.path.z3D.trimmed().isEmpty()) filled++;

    return filled >= 1;
}

void MainWindow::checkPath3DFields()
{
    // Stessa guardia di checkPathFields: timer non ancora costruiti all'avvio.
    if (!m_paths || !ui->btnDeparture3D) return;

    if (pathFieldsShowObject()) {
        refreshPathControls();
        updateViewButtonsEnabled();
        return;
    }
    if (pathRunning(CameraPaths::Path3D)) {
        ui->btnDeparture3D->setEnabled(true);
    } else {
        ui->btnDeparture3D->setEnabled(hasPath3DInput());
    }
    updateViewButtonsEnabled();
}

void MainWindow::updateViewButtonsEnabled()
{
    // I tasti Tangent/Center View rispecchiano i rispettivi Departure: attivi
    // se il proprio path e' in corsa O i suoi campi sono compilati. Anche a
    // path ALTRUI in corsa il View resta attivo coi campi compilati: per il
    // subentro 3D<->4D (handoff) si deve poter pre-selezionare la vista con
    // cui partira' l'altro path (m_scene.pathViewMode4D/m_scene.pathViewMode3D sono letti nei tick).
    bool path4D = pathRunning(CameraPaths::Path4D);
    bool path3D = pathRunning(CameraPaths::Path3D);
    // Sono viste della camera: l'oggetto selezionato non ne ha.
    const bool cameraFields = !pathFieldsShowObject();
    ui->pushView->setEnabled(cameraFields && (path4D || hasPath4DInput()));
    ui->pushView3D->setEnabled(cameraFields && (path3D || hasPath3DInput()));

    // Gli slider FOV seguono lo stesso ciclo di vita dei path (questa funzione
    // e' chiamata ovunque un path parta o si fermi); il fattore proiezione e'
    // coperto dalla chiamata gemella in updateProjectionButtonText().
    // NB: lo STOP di un path NON tocca il FOV: l'immagine si congela
    // sull'ultimo fotogramma (posa E prospettiva). Il ritorno al default 45
    // avviene in GLWidget::resetTransformations, cioe' solo quando la vista
    // viene davvero resettata (Reset view, cambio tab, load).

    // Mentre un path qualsiasi controlla la telecamera, i tasti di spostamento a
    // click dei dock 3D/4D sono disabilitati. Chiamato ovunque si avvii/fermi un
    // path (in coppia con setPathAnimating), quindi resta sempre sincronizzato.
    // I comandi mouse 3D (rotazione/zoom) sono bloccati a parte in InputHandler
    // via GLWidget::isPathAnimating(), salvo sull'oggetto selezionato di una scena.
    setNavControlsEnabled(!(path4D || path3D || driveRunning()));
    // Il RESET della traiettoria modellata col mouse, nella riga del Departure.
    refreshPathReshapeButtons();
}

void MainWindow::setNavControlsEnabled(bool enabled)
{
    // Tasti di spostamento a click dei dock 3D/4D (X±, Y±, left/right, roll, ...).
    for (QPushButton* btn : m_navButtons) {
        if (btn) btn->setEnabled(enabled);
    }

    // Con un oggetto selezionato i tasti del dock 3D muovono lui e non la
    // camera (GLWidget::virtualMove): il path non c'entra, come per la rotella.
    if (!enabled && ui->glWidget->objectZoomActive()) {
        for (QPushButton *b : { ui->btnForward, ui->btnBackward, ui->btnLeft, ui->btnRight,
                                ui->btnUp, ui->btnDown, ui->btnRollLeft, ui->btnRollRight })
            if (b) b->setEnabled(true);
    }

    // RIACCENSIONE NON INCONDIZIONATA. Questa funzione spegne i tasti mentre un
    // path guida la telecamera e li riaccende quando finisce, ma 'enabled=true'
    // significa "il path non comanda piu'", NON "tutti questi tasti hanno
    // senso adesso": in Ray Marching gli spostamenti X/Y/Z dell'osservatore
    // restano spenti in ogni caso (scrivono u_observerPos, che il template del
    // marcher non legge, e sarebbero un doppio spostamento rispetto alla
    // matrice di vista -- vedi updateRenderState).
    // Senza questo ripristino bastava DIGITARE in un campo path per riaccenderli:
    // textChanged -> checkPathFields -> updateViewButtonsEnabled ->
    // setNavControlsEnabled(true), e i tasti tornavano attivi a sproposito.
    // I vincoli di modalita' li decide updateRenderState, con gli STESSI due
    // gate usati la': gli spostamenti dell'osservatore sono sempre spenti in
    // Ray Marching, mentre P+/P- e le rotazioni 4D dipendono da rot4DUsable
    // (accesi nel solo sotto-tab Cross Section, dove governano quota e
    // inclinazione del piano di sezione). Lo stesso sull'ambiente di una scena
    // 3D, il cui 4D sono le Cross Section (vedi updateRenderState).
    if (enabled && (implicitMode() || (sceneEnvironmentSelected() && !sceneIs4D()))) {
        for (QPushButton *b : { ui->btnXPlus, ui->btnXMinus,
                                ui->btnYPlus, ui->btnYMinus,
                                ui->btnZPlus, ui->btnZMinus,
                                ui->btnLightMode }) {
            if (b) b->setEnabled(false);
        }
        for (QPushButton *b : { ui->btnPPlus, ui->btnPMinus })
            if (b) b->setEnabled(selectedRotates4D() || sphericalSectionQuota());
    }
    // Rotazioni 4D a scatto: solo dove agiscono (in ray marching il Cross
    // Section; non un oggetto parametrico rigido, in una scena 3D).
    if (enabled && !selectedRotates4D()) {
        for (QPushButton *b : { ui->btnOmegaAhead, ui->btnOmegaRear,
                                ui->btnPhiAhead,   ui->btnPhiRear,
                                ui->btnPsiAhead,   ui->btnPsiRear })
            if (b) b->setEnabled(false);
    }
}

float MainWindow::pathSpeed3D() const { return m_scene.pathSpeed3D / 1000.0f; }
float MainWindow::pathSpeed4D() const { return m_scene.pathSpeed4D / 1000.0f; }

// Lo slider taglia da se' i valori fuori dal suo intervallo: lo stato fa lo
// stesso, o il Save scriverebbe una velocita' che lo slider non mostra.
void MainWindow::setPathSpeed3D(int speed)
{
    m_scene.pathSpeed3D = qBound(ui->speed3DSlider->minimum(), speed, ui->speed3DSlider->maximum());
    const QSignalBlocker b(ui->speed3DSlider);
    ui->speed3DSlider->setValue(m_scene.pathSpeed3D);
}

void MainWindow::setPathSpeed4D(int speed)
{
    m_scene.pathSpeed4D = qBound(ui->speed4DSlider->minimum(), speed, ui->speed4DSlider->maximum());
    const QSignalBlocker b(ui->speed4DSlider);
    ui->speed4DSlider->setValue(m_scene.pathSpeed4D);
}

void MainWindow::setPathViewModes(CameraPathMode mode4D, CameraPathMode mode3D)
{
    m_scene.pathViewMode4D = mode4D;
    m_scene.pathViewMode3D = mode3D;
    ui->pushView->setText(m_scene.pathViewMode4D == ModeTangential ? "Tangent View" : "Center View");
    ui->pushView3D->setText(m_scene.pathViewMode3D == ModeTangential ? "Tangent View" : "Center View");
}

void MainWindow::resetMotionControls()
{
    // La scena nuova non eredita i comandi dei path di quella di prima. Li
    // riscrivevano solo i record: dopo NEW, un cambio di modalita' o il load di
    // una superficie, un path scritto da capo partiva con la vista (Center) e
    // la velocita' del record appena lasciato, e il Save scriveva come moto
    // attivo quello del record di prima.
    setPathViewModes(ModeTangential, ModeTangential);
    setPathSpeed3D(10);
    setPathSpeed4D(10);
    m_scene.lastCameraMotion.clear();
    m_compiledPath4D.clear();
    if (ui->glWidget && ui->glWidget->getEngine())
        ui->glWidget->environmentEngine()->clearPathEquations();
}

void MainWindow::onToggleViewClicked()  // path 4D (pushView)
{
    setPathViewModes(m_scene.pathViewMode4D == ModeTangential ? ModeCentered : ModeTangential,
                     m_scene.pathViewMode3D);
}

void MainWindow::onToggleView3DClicked()  // path 3D (pushView3D)
{
    setPathViewModes(m_scene.pathViewMode4D,
                     m_scene.pathViewMode3D == ModeTangential ? ModeCentered : ModeTangential);
}

void MainWindow::refreshRotationSpeedLabels()
{
    if (!ui->glWidget) return;
    // Un decimale, come il passo dei tasti +/- (0.1); lo zero senza segno.
    auto show = [](QLabel *label, float v) {
        v = std::round(v * 10.0f) / 10.0f;
        if (std::abs(v) < 0.01f) v = 0.0f;
        label->setText(QString::number(v, 'f', 1));
    };
    show(ui->lblNutVal,   ui->glWidget->getNutationSpeed());
    show(ui->lblPrecVal,  ui->glWidget->getPrecessionSpeed());
    show(ui->lblSpinVal,  ui->glWidget->getSpinSpeed());
    show(ui->lblOmegaVal, ui->glWidget->getOmegaSpeed());
    show(ui->lblPhiVal,   ui->glWidget->getPhiSpeed());
    show(ui->lblPsiVal,   ui->glWidget->getPsiSpeed());
}

void MainWindow::setupSpeedControl(QPushButton* btnPlus, QPushButton* btnMinus,
                                   std::function<float()> getter, std::function<void(float)> setter) {

    // 1. Pulizia totale delle connessioni per evitare comandi fantasma
    disconnect(btnPlus, &QPushButton::clicked, nullptr, nullptr);
    disconnect(btnMinus, &QPushButton::clicked, nullptr, nullptr);

    auto changeVal = [this, getter, setter](int direction) {
        // Usiamo un passo di 0.1
        float step = 0.1f;

        // 2. Il valore corrente e' quello del MOTORE. Prima si rileggeva
        // l'etichetta: due copie della stessa velocita', e bastava che una
        // scrittura programmatica toccasse una sola delle due perche' il tasto
        // ripartisse da un valore che il motore non aveva.
        float currentVal = getter();

        // 3. Calcolo del nuovo valore
        // Moltiplichiamo la direzione (1 o -1) per lo step
        float newVal = currentVal + (static_cast<float>(direction) * step);

        // 4. ARROTONDAMENTO CRITICO:
        // Arrotondiamo a 1 decimale PRIMA di ogni altra operazione
        newVal = std::round(newVal * 10.0f) / 10.0f;

        // 5. Gestione dello zero assoluto (Zero-Snap)
        // Se siamo molto vicini allo zero, forziamolo a 0.0 per resettare il segno
        if (std::abs(newVal) < 0.01f) {
            newVal = 0.0f;
        }

        // 6. Invio al motore, poi l'etichetta dal motore
        setter(newVal);
        refreshRotationSpeedLabels();

        // 8. Se tutto è fermo, riporta il tasto a START
        if (ui->glWidget) {
            bool anyMotion = std::abs(ui->glWidget->getNutationSpeed()) > 0.001f ||
                    std::abs(ui->glWidget->getPrecessionSpeed()) > 0.001f ||
                    std::abs(ui->glWidget->getSpinSpeed()) > 0.001f ||
                    std::abs(ui->glWidget->getOmegaSpeed()) > 0.001f ||
                    std::abs(ui->glWidget->getPhiSpeed()) > 0.001f ||
                    std::abs(ui->glWidget->getPsiSpeed()) > 0.001f;

            if (!anyMotion) {
                    // Se si azzera tutto, fermiamo l'animazione per sicurezza
                    ui->glWidget->pauseMotion();
                    if (ui->btnStart_2) ui->btnStart_2->setText("GO");
                } else {
                    // Aggiorniamo il tasto solo in base allo stato REALE dell'animazione.
                    if (ui->btnStart_2) {
                        ui->btnStart_2->setText(ui->glWidget->isAnimating() ? "STOP" : "GO");
                    }
                }

                updateMasterButtonState();
                ui->glWidget->update();
        }
    };

    // Usiamo il contesto 'this' per garantire che la connessione sia stabile
    connect(btnPlus, &QPushButton::clicked, this, [changeVal](){ changeVal(1); });
    connect(btnMinus, &QPushButton::clicked, this, [changeVal](){ changeVal(-1); });
}

void MainWindow::updateProjectionButtonText()
{
    // Chiamata dopo ogni cambio di proiezione e di spazio (toggle, load,
    // setSceneSpace).
    int mode = (int)ui->glWidget->projectionMode;
    QString txt;
    // Il terzo posto: il Panorama sulla superficie in ray marching e nelle
    // scene R3, il semispazio nelle scene H3.
    const bool panoramaHere = ui->glWidget->panoramaContext();
    const bool halfSpaceHere = m_sceneSpace == SceneSpace::SpaceH3;

    if (mode == 0) {
        txt = "Orthogonal";
    } else if (mode == 1) {
        txt = "Perspective";
    } else if (mode == 2) {
        // Il terzo posto: la stereografica 4D sulle superfici a mesh, il
        // Panorama 360 sulle implicite (GLWidget::panoramaContext, decisione
        // dell'utente del 2026-12-09).
        txt = panoramaHere ? "Panorama" : halfSpaceHere ? "Half-space" : "Stereographic";
    }

    // Aggiorna il NUOVO tasto sulla status bar
    if (m_btnProjection) { m_btnProjection->setText(txt); }
    // IN UNA SCENA S3 le tre proiezioni sono tre viste dello spazio
    // (GLWidget::curvedOutsideView, sphericalChartView): il tooltip le dice.
    // Altrove nessun tooltip, come prima.
    // SULLE IMPLICITE il terzo posto e' il Panorama: il tooltip dice cos'e'.
    if (m_btnProjection && panoramaHere) {
        m_btnProjection->setToolTip(QStringLiteral(
            "Projection of the %1. Perspective and Orthogonal: the camera's view. Panorama: the whole "
            "sphere of directions around the camera, 360° across the width like a 360° photo: ahead in the "
            "centre, behind at the left and right edges, up and down at the top and bottom. In Panorama the "
            "field of view does not apply.")
            .arg(m_sceneSpace == SceneSpace::Space3D ? QStringLiteral("scene") : QStringLiteral("surface")));
    } else if (m_btnProjection && halfSpaceHere) {
        // IN UNA SCENA H3 le tre viste dello spazio iperbolico.
        m_btnProjection->setToolTip(QStringLiteral(
            "Projection of the hyperbolic scene. Perspective: from inside H³. Half-space: from outside, the "
            "upper half-space model, seen from above at a slant: the boundary at infinity is the floor, with the "
            "sky painted on it, and the top of the Orthogonal view goes up to infinity; objects shrink towards "
            "the floor. Orthogonal: from outside, the Poincaré ball."));
    } else if (m_btnProjection) {
        m_btnProjection->setToolTip(m_sceneSpace != SceneSpace::SpaceS3 ? QString() : QStringLiteral(
            "Projection of the spherical scene. Perspective: from inside S³, where light travels along great "
            "circles and each object is also seen the other way round, behind the fog. Stereographic: from "
            "outside, S³ projected from the point opposite the centre of the scene, which goes to infinity. "
            "Orthogonal: from outside, the two halves of S³, around the centre and around its opposite point, "
            "each flattened onto a ball, side by side, the right one seen from the other side, like the southern "
            "disc of a globe seen from below: the sides facing each other are the same place, where a dragged "
            "object passes from one ball to the other. There the wheel magnifies the map, the right button "
            "moves it, and Shift with the left button slides the sphere from one ball to the other."));
    }

    // Chiamata a ogni cambio di proiezione (toggle, load preset/record, init).
    // In H3 la distanza raggiunta dal reticolo dipende dalla proiezione; in S3
    // la nebbia c'e' solo da dentro. Qui passa anche il cambio di spazio: la
    // texture dello sfondo, che in S3 non si dipinge.
    refreshLatticeControls();
    refreshFogControls();
    refreshBackgroundTextureControls();
    // Nel Panorama il campo visivo non vale: lo slider FOV si spegne.
    refreshFovControls();
    refreshProjectionForDrive();   // in volo in H3 e S3: spento, col suo tooltip
}


void MainWindow::applyCameraFov(float deg)
{
    const float v = qBound(20.0f, deg, 110.0f);

    m_scene.fov = v;

    if (ui->lblValFov)
        ui->lblValFov->setText(QString::number(qRound(v)) + QString::fromUtf8("°"));

    if (ui->fovSliderMain) {
        bool old = ui->fovSliderMain->blockSignals(true);
        ui->fovSliderMain->setValue(qRound(v));
        ui->fovSliderMain->blockSignals(old);
    }

    if (ui->glWidget)
        ui->glWidget->setCameraFov(v);
}

void MainWindow::toggleProjection()
{
    // SCENA VUOTA DI NEW: la proiezione non ha niente da mostrare. Prima
    // cambiava lo stesso, e al preset successivo la scena risultava da salvare.
    // Non e' vuota una scena col solo reticolo (in H3 la vista da fuori e'
    // la proiezione ortogonale; in una scena 3D il {4,3,4}) o con la sola
    // texture di sfondo: li' la proiezione si sceglie (richiesta dell'utente,
    // 2026-11-15).
    GLWidget *gl = ui->glWidget;
    if (driveLocksProjection()) return;   // in volo in H3 e S3 resta la Perspective
    const bool latticeShown = gl && gl->sceneLatticeShown();
    const bool backgroundShown = gl && gl->isBackgroundTextureEnabled();
    if (isWholeSceneEmpty() && !latticeShown && !backgroundShown) {
        InputValidator::showEmptySceneNotice(this, "Nothing to project");
        return;
    }

    // Leggi modo attuale forzandolo a intero (0=Ortho, 1=Persp, 2=Wide)
    int current = (int)ui->glWidget->projectionMode;

    // Calcola il prossimo (aggiunge 1 e torna a 0 quando arriva a 3).
    int nextMode = (current + 1) % 3;

    // Applica
    ui->glWidget->setProjectionMode(nextMode);

    // Aggiorna il testo e forza il repaint
    updateProjectionButtonText();
    ui->glWidget->update();
}
