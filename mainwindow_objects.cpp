// mainwindow_objects.cpp - Gli OGGETTI DELLA SCENA lato MainWindow (2.0).
// Ogni oggetto del GLWidget ha qui la sua sessione: la parte dei dock che e'
// sua (ObjectState) e lo stato di lavoro che segue il selezionato. La sessione
// del selezionato e' aperta nei membri di MainWindow (m_scene & co.); cambiare
// oggetto la chiude, apre quella dell'altro e ridisegna i dock. Il motore non
// si tocca: ogni oggetto ha gia' il suo stato nel GLWidget.

#include "mainwindow_p.h"
#include "scenehintoverlay.h"

#include <QComboBox>
#include "uistylemanager.h"
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMessageBox>
#include <QFontMetrics>

void MainWindow::saveObjectSession(ObjectSession &s) const
{
    s.state = m_scene;   // la sola parte dell'oggetto (ObjectState)
    s.eqApplied = m_eqApplied;
    for (int i = 0; i < 6; ++i) s.spaceLimitsApplied[i] = m_spaceLimitsApplied[i];
    s.meshVisibleExpr = m_meshVisibleExpr;
    s.lastSectionCount = m_lastSectionCount;
    s.lastAppliedMeshCount = m_lastAppliedMeshCount;
    s.lastSourceUsesMesh = m_lastSourceUsesMesh;
    s.lastParametricSteps = m_lastParametricSteps;
    s.lastImplicitSteps = m_lastImplicitSteps;
    s.lastImplicitS = m_lastImplicitS;
    s.shellThicknessBeforeSolid = m_shellThicknessBeforeSolid;
    s.textureModified = m_textureModified;
    s.implicitAlphaDisabled = m_implicitAlphaDisabled;
    s.implicitWarnShown = m_implicitWarnShown;
    s.metricScriptBody = m_metricScriptBody;
    s.currentTexturePresetPath = m_currentTexturePresetPath;
    s.textureHintText = m_currentTextureHintText;
    s.textureHintSeconds = m_currentTextureHintSeconds;
    // Il messaggio del preset e' dell'oggetto: quello dell'ambiente e' il
    // messaggio della scena, quello di un oggetto il messaggio della sua Shape.
    s.hintText = m_currentHintText;
    s.hintSeconds = m_currentHintSeconds;
    s.soundScriptText = m_scene.soundScriptText;
    s.soundLibName = m_scene.soundLibName;
    s.userStoppedSound = m_userStoppedSound;
    s.userStoppedGeomClock = m_userStoppedGeomClock;
    s.userStoppedTexClock = m_userStoppedTexClock;
    s.userStoppedMeshTexClock = m_userStoppedMeshTexClock;
    s.userStoppedBorderTexClock = m_userStoppedBorderTexClock;
    s.userStoppedVolumeClock = m_userStoppedVolumeClock;
    s.meshTextureScriptText = m_meshTextureScriptText;
    s.meshTextureScriptBase = m_meshTextureScriptBase;
    s.meshTextureScriptPart = m_meshTextureScriptPart;
    s.borderTextureScriptText = m_borderTextureScriptText;
    s.borderTextureScriptBase = m_borderTextureScriptBase;
    s.surfaceOrigin = int(m_surfaceOrigin);
    s.parametricApplied = m_parametricApplied;
    s.implicitApplied = m_implicitApplied;
    s.rmTextureApplied = m_rmTextureApplied;
    s.cleanScene = m_cleanScene;
    s.appliedSurface = m_appliedSurface;
    s.cleanTexture = m_cleanTexture;
    s.pickedTexture = m_pickedTexture;
    s.cleanSound = m_cleanSound;
    s.pickedSound = m_pickedSound;
    s.viewTouched = m_viewTouched;
    // Il flusso geodetico: dove e' arrivato e se avanza. Da qui, finche' non lo
    // si riseleziona, lo porta avanti advanceGeodesicObjectsBy.
    s.geoTime = m_geoTime;
    s.geoAnimating = selectedGeoFlowRunning();
    // I suoi moduli per il master della scena (sceneMasterState).
    const MasterActivity a = masterActivity();
    s.activity.eqAvailable = a.eqAvailable;
    s.activity.eqRunning = a.eqRunning;
    s.activity.texAvailable = a.texAvailable;
    s.activity.texRunning = a.texRunning;
    s.activity.texAnyRunning = a.texAnyRunning;
    s.activity.borderAvailable = a.borderAvailable;
    s.activity.borderRunning = a.borderRunning;
    s.activity.rotationAvailable = hasAnyRotationSpeed();
    s.activity.fromGeo = s.geoAnimating;
    s.activity.volAvailable = a.volAvailable;
    s.textureViewTouched = m_textureViewTouched;
    // Si chiude modificato? Le modifiche di un oggetto non selezionato non
    // cambiano finche' non lo si riapre: basta ricordarlo qui.
    s.dirtyAtClose = false;
    for (const QString &k : objectUnsavedKeys())
        if (k.startsWith(QLatin1String("scena:"))) { s.dirtyAtClose = true; break; }
}

void MainWindow::openObjectSession(const ObjectSession &s)
{
    static_cast<ObjectState &>(m_scene) = s.state;   // la scena resta com'e'
    m_eqApplied = s.eqApplied;
    for (int i = 0; i < 6; ++i) m_spaceLimitsApplied[i] = s.spaceLimitsApplied[i];
    m_meshVisibleExpr = s.meshVisibleExpr;
    m_lastSectionCount = s.lastSectionCount;
    m_lastAppliedMeshCount = s.lastAppliedMeshCount;
    m_lastSourceUsesMesh = s.lastSourceUsesMesh;
    m_lastParametricSteps = s.lastParametricSteps;
    m_lastImplicitSteps = s.lastImplicitSteps;
    m_lastImplicitS = s.lastImplicitS;
    m_shellThicknessBeforeSolid = s.shellThicknessBeforeSolid;
    m_textureModified = s.textureModified;
    m_implicitAlphaDisabled = s.implicitAlphaDisabled;
    m_implicitWarnShown = s.implicitWarnShown;
    m_metricScriptBody = s.metricScriptBody;
    m_currentTexturePresetPath = s.currentTexturePresetPath;
    m_currentTextureHintText = s.textureHintText;
    m_currentTextureHintSeconds = s.textureHintSeconds;
    m_currentHintText = s.hintText;
    m_currentHintSeconds = s.hintSeconds;
    m_scene.soundScriptText = s.soundScriptText;
    m_scene.soundLibName = s.soundLibName;
    m_userStoppedSound = s.userStoppedSound;
    refreshScriptEditor();
    m_userStoppedGeomClock = s.userStoppedGeomClock;
    m_userStoppedTexClock = s.userStoppedTexClock;
    m_userStoppedMeshTexClock = s.userStoppedMeshTexClock;
    m_userStoppedBorderTexClock = s.userStoppedBorderTexClock;
    m_userStoppedVolumeClock = s.userStoppedVolumeClock;
    m_meshTextureScriptText = s.meshTextureScriptText;
    m_meshTextureScriptBase = s.meshTextureScriptBase;
    m_meshTextureScriptPart = s.meshTextureScriptPart;
    m_borderTextureScriptText = s.borderTextureScriptText;
    m_borderTextureScriptBase = s.borderTextureScriptBase;
    m_surfaceOrigin = static_cast<decltype(m_surfaceOrigin)>(s.surfaceOrigin);
    m_parametricApplied = s.parametricApplied;
    m_implicitApplied = s.implicitApplied;
    m_rmTextureApplied = s.rmTextureApplied;
    m_cleanScene = s.cleanScene;
    m_appliedSurface = s.appliedSurface;
    m_cleanTexture = s.cleanTexture;
    m_pickedTexture = s.pickedTexture;
    m_cleanSound = s.cleanSound;
    m_pickedSound = s.pickedSound;
    m_viewTouched = s.viewTouched;
    m_textureViewTouched = s.textureViewTouched;
}

void MainWindow::selectSceneObject(int index)
{
    GLWidget *gl = ui->glWidget;
    const int current = gl->selectedObject();
    if (index < 0 || index >= gl->objectCount() || index == current) return;
    saveObjectSession(m_objectSessions[current]);
    // m_geoAnimTimer e' il flusso del SELEZIONATO: passa all'oggetto aperto.
    // Quello lasciato, se era in moto, continua con m_geoObjectsTimer.
    setSelectedGeoFlowRunning(false);
    gl->selectObject(index);
    loadObjectPathText();
    openObjectSession(m_objectSessions[index]);
    m_geoTime = m_objectSessions[index].geoTime;
    if (m_objectSessions[index].geoAnimating && m_geoAnimTimer) setSelectedGeoFlowRunning(true);
    showSelectedObject();
    // La Library segue l'oggetto: la sua Shape/il suo record, e la sua texture
    // (showSelectedObject), non piu' solo la scena dell'ambiente.
    focusLibraryPath(m_objectSessions[index].libraryPath);
    refreshObjectsUi();
    syncGeodesicObjectsTimer();
}

void MainWindow::focusLibraryPath(const QString &path)
{
    if (path.isEmpty()) return;
    QTreeWidget *target = nullptr;
    QTreeWidgetItem *item = nullptr;
    for (const LibraryBranch &b : libraryBranches()) {
        if (b.type != LibraryType::Surface && b.type != LibraryType::Motion
            && b.type != LibraryType::Scene) continue;
        if ((item = LibraryTreeFocus::itemAt(b.tree, path))) { target = b.tree; break; }
    }
    if (!item) return;
    // La scena caricata resta evidenziata accanto alla voce dell'oggetto.
    QTreeWidgetItem *sceneItem = nullptr;
    if (ui->glWidget->objectCount() > 1 && !m_objectSessions.empty())
        sceneItem = LibraryTreeFocus::itemAt(ui->treeScenes, m_objectSessions[0].scenePath);
    for (const LibraryBranch &b : libraryBranches()) {
        if (b.type != LibraryType::Surface && b.type != LibraryType::Motion
            && b.type != LibraryType::Scene) continue;
        const QSignalBlocker blocker(b.tree);
        b.tree->clearSelection();
        b.tree->setCurrentItem(nullptr);
        if (b.tree == target) LibraryTreeFocus::focus(b.tree, item);
        if (b.tree == ui->treeScenes && sceneItem) LibraryTreeFocus::focus(b.tree, sceneItem);
    }
    m_lastLoadedLibraryItem = item;
}

void MainWindow::advanceGeodesicObjectsBy(double dtSeconds)
{
    GLWidget *gl = ui->glWidget;
    if (!gl) return;
    const int selected = gl->selectedObject();
    for (int k = 0; k < gl->objectCount() && k < int(m_objectSessions.size()); ++k) {
        ObjectSession &s = m_objectSessions[k];
        // Fuori dalla sua finestra della timeline il flusso resta fermo.
        if (k == selected || !s.geoAnimating || !gl->isObjectOnStage(k)) continue;
        // La stessa velocita' del selezionato (advanceGeodesicFlowBy): 0.015
        // unita' per tick nominale di 16 ms.
        s.geoTime += 0.015 * (dtSeconds * 1000.0 / 16.0);
        // Un errore ferma il SUO flusso, in silenzio: i popup sono dell'oggetto
        // selezionato, e riselezionandolo il Run lo rimette in moto.
        if (!updateGeodesicObject(k)) s.geoAnimating = false;
    }
    syncGeodesicObjectsTimer();
}

bool MainWindow::updateGeodesicObject(int k)
{
    GLWidget *gl = ui->glWidget;
    if (!gl || k < 0 || k >= gl->objectCount() || k >= int(m_objectSessions.size())) return false;
    SurfaceEngine *engine = gl->objectEngine(k);
    if (!engine) return false;
    const ObjectSession &s = m_objectSessions[k];
    // Gli ingressi APPLICATI, come fa il selezionato a moto in corso: le
    // equazioni dell'ultimo Run, il dominio e le costanti del suo motore.
    const EquationTexts &eq = s.eqApplied ? *s.eqApplied : s.state.eq;
    GeodesicInputs in;
    in.x = eq.x; in.y = eq.y; in.z = eq.z; in.p = eq.p;
    in.u = eq.geoU; in.v = eq.geoV; in.w = eq.geoW;
    in.du = eq.geoDU; in.dv = eq.geoDV; in.dw = eq.geoDW;
    in.conform = eq.conform;
    in.metric = s.metricScriptBody;
    in.uMin = engine->getUMin(); in.uMax = engine->getUMax();
    in.vMin = engine->getVMin(); in.vMax = engine->getVMax();
    in.steps = std::min(s.state.steps, 500);
    in.constants = gl->objectConstants(k);
    QString error;
    return computeGeodesicMesh(k, in, s.geoTime, &error) == GeoMeshResult::Ok;
}

void MainWindow::syncGeodesicObjectsTimer()
{
    GLWidget *gl = ui->glWidget;
    if (!gl) return;
    bool any = false;
    for (int k = 0; k < gl->objectCount() && k < int(m_objectSessions.size()); ++k)
        if (k != gl->selectedObject() && m_objectSessions[k].geoAnimating) any = true;
    if (!any || !isVisible()) {
        if (m_geoObjectsTimer) m_geoObjectsTimer->stop();
        return;
    }
    if (!m_geoObjectsTimer) {
        m_geoObjectsTimer = new QTimer(this);
        m_geoObjectsTimer->setInterval(16);
        connect(m_geoObjectsTimer, &QTimer::timeout, this, [this]() {
            // Durante il REC lo avanza il loop del recorder, col dt del frame.
            if (m_isRecording || !ui->glWidget || !ui->glWidget->getRhi()) return;
            advanceGeodesicObjectsBy(m_geoObjectsTimer->interval() / 1000.0);
        });
    }
    if (!m_geoObjectsTimer->isActive()) m_geoObjectsTimer->start();
}

int MainWindow::addSceneObject(const QString &name)
{
    // Nulla si ferma: se l'ambiente ruota, da qui in poi gira con lui tutta la
    // scena (GLWidget::sceneRotation).
    const int index = ui->glWidget->addObject();
    m_objectSessions.resize(index + 1);
    m_objectSessions[index].name = name;
    refreshObjectsUi();
    return index;
}

int MainWindow::addPresetAsObject(const LibraryItem &d, const QString &name)
{
    // L'oggetto nuovo, selezionato, coi dock sulla sua sessione vuota; poi lo
    // stesso load di una Shape, ristretto all'oggetto (asObject): la scena --
    // camera, sfondo, path, suono, luce 4D -- resta com'e'.
    const int index = addSceneObject(name);
    // Con la P solo in 4D o da un file di scena: la tiene (refuseSceneObjectP).
    m_objectSessions[index].enteredWithP = itemHasP(d);
    m_objectSessions[index].sphericalSection = itemIsSphericalSection(d, QString());   // la chiave "space" del record
    m_objectSessions[index].sphericalNative = itemIsSphericalNative(d, QString());
    selectSceneObject(index);
    // Durante il load un reset annidato (cambio di linguetta) non deve tornare
    // al solo ambiente: toglierebbe l'oggetto che si sta riempiendo.
    const bool wasLoading = m_loadingAsObject;
    m_loadingAsObject = true;
    // Il load ristretto all'oggetto non passa da showSceneHint: il messaggio
    // della Shape si scrive qui, nell'oggetto selezionato.
    m_currentHintText = d.hintText.trimmed();
    m_currentHintSeconds = d.hintSeconds;
    // Un record (gli oggetti di una scena salvata, i duplicati) porta anche
    // texture, fasce e moti: il suo load, ristretto all'oggetto.
    if (d.type == LibraryType::Motion) applyMotionExample(d, /*asObject=*/true);
    else applySurfaceExample(d, /*asObject=*/true);
    // UN OGGETTO SENZA SUPERFICIE (Add del dock Objects, o salvato cosi' in una
    // scena) resta vuoto, del suo tipo, come dopo NEW. Il motore lo svuota gia'
    // il load del record (runRecordGeometry); in ray marching pero' il campo
    // prende la sfera di default (safeImplicitEquation), e senza equazione 4D
    // la linguetta Cross Section non si apre (choicesFromItem).
    if (d.isImplicitMode && recordHasNoSurface(d)) {
        setCrossSectionTab(d.usesCrossSection);
        setRmText(d.usesCrossSection ? &ImplicitTexts::crossSection : &ImplicitTexts::equation, QString());
        applyEmptySurfaceToEngine();
        updateRenderState();
    }
    m_loadingAsObject = wasLoading;
    // Il radio Volume per l'oggetto caricato: entra selezionato e vuoto, e solo
    // il load gli da' il ray marching (il dentro del suo volume).
    refreshVolumeTargetAvailability();
    // L'oggetto e' quello del preset: pulito rispetto a se stesso. Che la
    // SCENA sia cambiata lo dice chi lo aggiunge (m_sceneObjectsChanged).
    markSceneClean();
    return index;
}

void MainWindow::removeSceneObject(int index)
{
    GLWidget *gl = ui->glWidget;
    if (index <= 0 || index >= gl->objectCount()) return;
    const bool wasSelected = gl->selectedObject() == index;
    // Il selezionato tolto lascia il posto a quello che lo precede
    // nell'elenco (l'ambiente solo se era il primo oggetto): prima si tornava
    // sempre all'ambiente. Lo si seleziona PRIMA di togliere, perche' la
    // sessione dell'oggetto si chiuda; gli indici precedenti non cambiano.
    if (wasSelected) selectSceneObject(index - 1);
    // Il suo GO se ne va con lui: senza altri oggetti in rotazione il tick si ferma.
    gl->setObjectRotating(index, false);
    gl->removeObject(index);
    m_objectSessions.erase(m_objectSessions.begin() + index);
    // Il suo suono se ne va con lui; le voci degli altri scorrono come gli indici.
    if (m_audioController) m_audioController->removeVoice(index);
    // Senza oggetti la rotazione della scena si azzera (GLWidget::removeObject):
    // anche quella d'apertura, o un RESET dopo un Add to Scene la rimetterebbe.
    if (gl->objectCount() == 1) m_startSceneRotation = GLWidget::SceneRotation();
    m_sceneObjectsChanged = true;
    refreshObjectsUi();
    // Tolta l'ultima Cross Section, l'ambiente non ha piu' ne' rotazioni 4D ne'
    // quota (environment4DUsable, sphericalSectionQuota): la selezione era gia'
    // passata a lui prima di toglierla, coi tasti ancora accesi.
    updateRotation4DControls();
    syncGeodesicObjectsTimer();
}

void MainWindow::restartSceneTimeline()
{
    if (!ui->glWidget) return;
    ui->glWidget->setSceneTime(0.0f);
    m_sceneTimeReached = 0.0f;
}

void MainWindow::advanceSceneBy(double dt, bool selectedGeoFlow)
{
    GLWidget *gl = ui->glWidget;
    // Path della camera: lo stesso avanzamento del tick live
    // (CameraPaths::advance), in tick REALI del suo timer (l'intervallo e' in
    // ms): la velocita' e' quella vista a schermo. Il vecchio 30.0f nominale
    // del recorder (vs 33.3 reali) rendeva i path ~11% piu' lenti nel video.
    for (CameraPaths::Path p : { CameraPaths::Path4D, CameraPaths::Path3D }) {
        if (!pathRunning(p)) continue;
        m_paths->advance(p, float(dt * 1000.0 / std::max(1, m_paths->interval(p))));
        break;   // uno solo: i due path sono esclusivi
    }
    // La guida libera, esclusiva coi path: lo stesso passo del tick dal vivo
    // (CameraDrive::advance), coi comandi in uso.
    if (driveRunning()) m_drive->advance(dt);
    // Rotazioni: lo stesso predicato del tick live (rotationTimer in corsa e
    // almeno un GO acceso) e la stessa cinematica (advanceRotationsBy, ogni
    // oggetto col suo GO). FUORI dalla catena dei path: in una scena gli
    // oggetti ruotano mentre la camera segue un path.
    if (gl->anyObjectRotating()) gl->advanceRotationsBy(float(dt));
    // Flussi geodetici, del selezionato e degli altri oggetti.
    if (selectedGeoFlow) advanceGeodesicFlowBy(dt);
    advanceGeodesicObjectsBy(dt);
    // Orologi di animazione (t di geometria, texture, sfondo, fasce) e path
    // degli oggetti. T avanza col moto della camera, path o rotazioni
    // dell'ambiente, qui sopra.
    gl->advanceClocksBy(float(dt));
}

void MainWindow::seekSceneTime(float target)
{
    GLWidget *gl = ui->glWidget;
    std::optional<CameraPaths::Path> path = cameraPath();
    if (!gl || m_isRecording) return;
    target = std::max(0.0f, target);
    // La camera della guida libera: il volo registrato al tempo T.
    if (driveOwnsCamera()) {
        m_drive->seekTo(target);
        m_sceneTimeReached = std::max(m_sceneTimeReached, target);
        refreshSceneTime();
        return;
    }
    // Path e rotazioni dell'ambiente si escludono: il cursore muove quello che ha
    // la camera. Un path scritto e fermo con il GO acceso (cameraPath() lo
    // restituisce lo stesso, e' l'ultimo moto avviato) non conta: muove la rotazione.
    if (path && !pathRunning(CameraPaths::Path4D) && !pathRunning(CameraPaths::Path3D)
        && gl->isObjectRotating(0) && gl->objectHasRotationSpeed(0))
        path.reset();
    // Senza path, il moto della camera sono le rotazioni dell'ambiente.
    if (!path) {
        if (!gl->objectHasRotationSpeed(0)) return;
        const float before = gl->sceneTime();
        gl->seekEnvironmentRotations(target);
        if (gl->sceneTime() < before) m_pathOutOfStep = true;
        m_sceneTimeReached = std::max(m_sceneTimeReached, target);
        refreshSceneTime();
        return;
    }
    seekPathTo(*path, target);
    m_sceneTimeReached = std::max(m_sceneTimeReached, target);
    refreshSceneTime();
}

void MainWindow::seekPathTo(CameraPaths::Path path, float target)
{
    GLWidget *gl = ui->glWidget;
    // Indietro si riparte da 0 (T compreso), poi avanti con CameraPaths::advance,
    // lo stesso del tick, UN TICK ALLA VOLTA alla velocita' di adesso: la
    // camera del path 4D dipende anche dal passo prima (la proiezione usa
    // l'osservatore precedente, l'anti-ribaltamento l'"up" precedente), e con
    // un salto unico il punto d'arrivo cambiava secondo da dove si partiva. Un
    // minuto sono 2000 tick: istantaneo. In corsa o fermo, il path resta
    // com'era; gli oggetti non si toccano (il cursore e' solo dell'ambiente).
    // Si riparte da 0 anche se il path e' rimasto indietro rispetto a T: vedi
    // m_pathOutOfStep.
    if (target < gl->sceneTime() || m_pathOutOfStep) m_paths->resetTime(path);
    m_pathOutOfStep = false;
    float ticks = (target - gl->sceneTime()) * 1000.0f / float(std::max(1, m_paths->interval(path)));
    // Prima il pezzo di tick, poi i tick interi: l'ultimo passo e' sempre un
    // tick, come dal vivo, e l'arrivo non dipende dalla partenza.
    const float fraction = ticks - std::floor(ticks);
    if (ticks <= 0.0f) m_paths->applyCameraAt(path, m_paths->time(path));
    else if (fraction > 1e-4f) m_paths->advance(path, fraction);
    for (int k = int(std::floor(ticks)); k > 0; --k) m_paths->advance(path, 1.0f);
    gl->setSceneTime(target);   // esatto, senza gli arrotondamenti dei tick
}

// La scala del cursore: almeno 10 s, e fino al piu' lontano fra il T
// raggiunto e i bordi delle finestre, a multipli di 5 s.
float MainWindow::sceneTimeSpan() const
{
    const GLWidget *gl = ui->glWidget;
    float span = std::max(10.0f, m_sceneTimeReached);
    if (gl) {
        span = std::max(span, gl->sceneTime());
        for (int k = 1; k < gl->objectCount(); ++k)
            span = std::max({ span, gl->objectWindowIn(k), gl->objectWindowOut(k) });
    }
    return std::ceil(span / 5.0f) * 5.0f;
}

void MainWindow::refreshSceneTimeSlider()
{
    if (!m_sceneTimeSlider || !m_objectWindowIn || !m_objectWindowOut || !ui->glWidget) return;
    GLWidget *gl = ui->glWidget;
    const float t = gl->sceneTime();
    m_sceneTimeReached = std::max(m_sceneTimeReached, t);
    // Il cursore muove il moto della camera dell'ambiente: un path, o le sue
    // rotazioni, o il volo della guida libera, ANCHE A MOTO FERMO: dopo STOP
    // serve a riavvolgere (decisione dell'utente, 2026-11-22; per un giro era
    // stato spento a moto fermo, ed era sbagliato). Spento solo senza un moto
    // da muovere e durante il REC.
    m_sceneTimeSlider->setEnabled((cameraPath().has_value() || gl->objectHasRotationSpeed(0) || driveOwnsCamera())
                                  && !m_isRecording);
    // Le finestre contano su T: senza un moto della camera T non corre.
    // Un oggetto fisso e' sempre in scena: niente finestra.
    const bool windows = gl->selectedObject() > 0 && !gl->objectFixed(gl->selectedObject()) && sceneTimeCanRun();
    m_objectWindowIn->setEnabled(windows);
    m_objectWindowOut->setEnabled(windows);
    m_sceneTimeValue->setText(QStringLiteral("%1 s").arg(double(t), 0, 'f', 1));
    if (m_sceneTimeSlider->isSliderDown()) return;   // lo sta muovendo l'utente
    const QSignalBlocker block(m_sceneTimeSlider);
    m_sceneTimeSlider->setMaximum(int(std::lround(sceneTimeSpan() * 10.0f)));
    m_sceneTimeSlider->setValue(int(std::lround(t * 10.0f)));
}

void MainWindow::setEnvironmentName(const QString &name)
{
    if (m_objectSessions.empty()) return;
    m_objectSessions[0].name = name;
    refreshObjectsUi();
}

// Il contatore tra parentesi, "Mobius 2 (2)": con lo spazio ("Mobius 2 2") non
// si distingueva da un nome che finisce con un numero.
QString MainWindow::uniqueObjectName(const QString &base) const
{
    auto taken = [this](const QString &n) {
        for (size_t k = 1; k < m_objectSessions.size(); ++k)
            if (m_objectSessions[k].name == n) return true;
        return false;
    };
    if (!taken(base)) return base;
    for (int i = 2;; ++i) {
        const QString n = QStringLiteral("%1 (%2)").arg(base).arg(i);
        if (!taken(n)) return n;
    }
}

const ObjectState &MainWindow::environmentState() const
{
    if (ui->glWidget->selectedObject() == 0 || m_objectSessions.empty())
        return static_cast<const ObjectState &>(m_scene);
    return m_objectSessions[0].state;
}

// In H3 e in S3 niente 4D: lo spazio e' 3D, e una rotazione 4D o un path 4D
// non sono isometrie dello spazio, deformerebbero gli oggetti. Spenti qui i
// moti (GO e scatti omega/phi/psi, path 4D della camera); il resto del dock 4D
// (osservatore, luce 4D) lo spegne setSceneSpace.
bool MainWindow::selectedRotates4D() const
{
    if (sceneSpaceCurved()) return false;
    if (selectedObjectFixed()) return false;   // un oggetto fisso non ha moti propri
    const bool environment = !ui->glWidget || ui->glWidget->selectedObject() == 0;
    // L'ambiente di una scena non ha superficie: le sue rotazioni 4D sono
    // quelle della scena (environment4DUsable).
    if (environment && sceneStarted()) return environment4DUsable();
    if (implicitMode()) return crossSectionTab() || (environment && environment4DUsable());
    return !ui->glWidget || !ui->glWidget->selectedObjectRigid();
}

// LA QUOTA DELLE CROSS SECTION IN S3 (P+/P-, GLWidget::ObsMovePPos): la sfera
// le taglia (kCrossSectionS3) e la quota sposta la forma 4D lungo p. Come in
// una scena 3D, con la Cross Section selezionata o con l'ambiente di una scena
// che ne ha una: la quota e' una sola per tutta la scena.
bool MainWindow::sphericalSectionQuota() const
{
    const GLWidget *gl = ui->glWidget;
    if (m_sceneSpace != SceneSpace::SpaceS3 || !gl) return false;
    const int k = gl->selectedObject();
    return k > 0 ? gl->objectUsesCrossSection(k) : gl->anyCrossSectionObject();
}

// IL DOCK 4D NELLE SCENE CURVE: spento tutto (path 4D, osservatore, scatti 4D,
// luce 4D), il contenuto e non le linguette, per poter tornare al 3D View. I
// singoli tasti tengono il loro stato e lo ritrovano uscendo. In S3 con la
// quota delle Cross Section (sphericalSectionQuota) il contenuto si accende e
// restano accesi solo P+/P- e lo slider che ne dosa il passo: gli altri
// controlli li spengono le loro regole (updateRenderState, updatePath4DControls).
void MainWindow::refreshDock4DGate()
{
    QWidget *content = dockContent(ui->dock4D);
    if (!content) return;
    const bool curved = sceneSpaceCurved();
    const bool quota = sphericalSectionQuota();
    content->setEnabled(!curved || quota);
    content->setToolTip(!curved ? QString()
                        : quota ? QStringLiteral("A spherical scene is a 3D space: here only P+ and P- work. They "
                                                 "move the 4D shape of the cross sections along P, through the "
                                                 "sphere that cuts them.")
                                : QStringLiteral("A %1 scene is a 3D space: 4D paths, 4D rotations and observer "
                                                 "moves don't apply.").arg(curvedSceneAdjective()));
}

// LE ROTAZIONI 4D DELL'AMBIENTE (GO, scatti, path 4D). Fuori dalle scene sono
// della sua superficie: parametrica o Cross Section. In una scena l'ambiente non
// ha superficie e le rotazioni girano gli oggetti: in 4D tutti, in 3D solo i
// tagli delle Cross Section (le parametriche sono rigide, GLWidget::rigidObject,
// e un ray marching 3D non ruota in 4D); in H3 e in S3 nessuno.
bool MainWindow::environment4DUsable() const
{
    if (sceneSpaceCurved()) return false;   // vedi selectedRotates4D
    if (sceneStarted())
        return sceneIs4D() || (ui->glWidget && ui->glWidget->anyCrossSectionObject());
    const ObjectState &env = environmentState();
    return !env.implicitMode || env.crossSectionTab;
}

void MainWindow::updateRotation4DControls()
{
    const bool on = selectedRotates4D();
    for (QPushButton *b : { ui->btnOmegaMinus, ui->btnOmegaPlus, ui->btnPhiMinus,
                            ui->btnPhiPlus, ui->btnPsiMinus, ui->btnPsiPlus })
        if (b) b->setEnabled(on);
    // In ray marching, e sull'ambiente di una scena 3D, P+/P- spostano la
    // quota del taglio delle Cross Section, comune a tutta la scena: con la
    // stessa regola delle rotazioni.
    // In S3 le rotazioni sono spente ma la quota resta (sphericalSectionQuota).
    if (implicitMode() || (sceneEnvironmentSelected() && !sceneIs4D()))
        for (QPushButton *b : { ui->btnPPlus, ui->btnPMinus })
            if (b) b->setEnabled(on || sphericalSectionQuota());
    refreshDock4DGate();
    updatePath4DControls();
    // Gli scatti sono anche tasti di navigazione: li ricalcola chi segue i path.
    updateViewButtonsEnabled();
}

bool MainWindow::environmentHasP() const
{
    const ObjectState &env = environmentState();
    return !env.implicitMode && SurfaceEngine::isFourthCoordinate(env.tubesTab ? env.tube.p : env.eq.p);
}

bool MainWindow::sceneIs4D() const
{
    return m_sceneSpace == SceneSpace::None ? environmentHasP() : m_sceneSpace == SceneSpace::Space4D;
}

bool MainWindow::sceneStarted() const
{
    return m_sceneSpace != SceneSpace::None || (ui->glWidget && ui->glWidget->objectCount() > 1);
}

QString MainWindow::curvedSceneAdjective() const
{
    return m_sceneSpace == SceneSpace::SpaceS3 ? QStringLiteral("spherical") : QStringLiteral("hyperbolic");
}

void MainWindow::setSceneSpace(SceneSpace space)
{
    const auto curved = [](SceneSpace s) { return s == SceneSpace::SpaceH3 || s == SceneSpace::SpaceS3; };
    const bool curvedChanged = m_sceneSpace != space && (curved(m_sceneSpace) || curved(space));
    // IL RETICOLO E' DELLA SCENA: riparte dai default quando una scena
    // comincia o finisce, non quando cambia spazio (switchSceneSpace: passa
    // allo spazio nuovo com'e'). Ogni scena comincia da None, anche quella
    // aperta da file (resetToSingleObject), che poi rimette il suo;
    // setSceneSpace gira anche annidata nei load, con lo stesso spazio.
    const bool sceneBeginsOrEnds = (space == SceneSpace::None) != (m_sceneSpace == SceneSpace::None);
    if (sceneBeginsOrEnds && ui->glWidget) ui->glWidget->resetSceneLattice();
    m_sceneSpace = space;
    // Finita la scena, lo stato di H3 messo da parte e la camera d'apertura
    // esatta non valgono per la prossima.
    if (space == SceneSpace::None) {
        m_h3SceneMemory = QJsonObject();
        m_s3SceneMemory = QJsonObject();
        m_startCameraPlacement.reset();
        // La scena girata finisce con lei (senza oggetti non la azzera nessuno).
        m_startSceneRotation = GLWidget::SceneRotation();
        if (ui->glWidget) ui->glWidget->setSceneRotation(m_startSceneRotation);
    }
    if (ui->glWidget) {
        ui->glWidget->setHyperbolicSpace(space == SceneSpace::SpaceH3);
        ui->glWidget->setSphericalSpace(space == SceneSpace::SpaceS3);
    }
    // IL VOLO DELLA GUIDA LIBERA E' DI UNO SPAZIO (R3, H3 o S3): entrando in
    // una scena curva o uscendone, o fra H3 e S3, la guida si spegne e il volo
    // si congeda. Chi cambia spazio lo fa gia' (switchSceneSpace, i load con
    // resetToSingleObject), e sulla scena vuota, da dove parte il tasto Scene,
    // il tasto DRIVE e' spento (driveAvailable): qui vale per tutti.
    if (curvedChanged) {
        stopDrive();
        releaseDriveCamera();
    }
    refreshDriveButton();
    if (m_h3CurvatureRow) {
        m_h3CurvatureRow->setVisible(curved(space));
        m_h3CurvatureRow->setToolTip(QStringLiteral(
            "Radius of curvature of the %1 space, in scene units. The smaller it is, the more the "
            "geometry shows; very large, the space is almost Euclidean. Objects and camera keep their "
            "positions and sizes in scene units.")
            .arg(space == SceneSpace::SpaceS3 ? QStringLiteral("spherical") : QStringLiteral("hyperbolic")));
    }
    refreshFogControls();
    // Il pannello del reticolo dello spazio nuovo: nascosto fuori dalle scene.
    refreshLatticeControls();
    // In H3 lo sfondo e' il cielo di H3: i radio della forma lo mostrano, spenti.
    updateBackgroundControlsGate();
    refreshDock4DGate();
    // In una scena 3D (e in H3 e S3, che sono spazi 3D) gli oggetti
    // parametrici sono rigidi (GLWidget::rigidObject).
    if (ui->glWidget) {
        ui->glWidget->setScene3D(space == SceneSpace::Space3D || curved(space));
        ui->glWidget->setScene4D(space == SceneSpace::Space4D);
    }
    // Il testo e il tooltip di Projection: le tre viste di H3 e di S3, il Panorama
    // in R3 (GLWidget::panoramaContext guarda setScene3D, quindi dopo: prima la
    // scena R3 appena avviata restava senza tooltip).
    updateProjectionButtonText();
    refreshSceneSlot();
    applySceneEnvironmentGating();
    // I moti 4D dell'ambiente dipendono dallo spazio (environment4DUsable): da
    // Scene 3D in poi spenti finche' non entra una Cross Section.
    updateRotation4DControls();
    refreshVolumeTargetAvailability();   // il Volume nelle scene R3, H3 e S3
    refreshSphericalNativeObjects();     // le superfici di S3, solo nelle scene S3
}

// La P di una Shape o di un record: come environmentHasP, dal file. Prima si
// leggeva il solo campo P, e uno script con la P (Clifford's Torus, i tori di
// Hopf, Calabi-Yau, Hopf Fibers), che il campo l'ha vuoto, entrava nelle
// scene 3D e H3 come la proiezione ferma di un oggetto 4D.
bool MainWindow::itemHasP(const LibraryItem &d)
{
    if (d.isImplicitMode) return false;
    if (SurfaceEngine::isFourthCoordinate(d.isTube ? d.tubeP : equationTextsFromItem(d).p)) return true;
    return loadsFromScript(d) && SurfaceEngine::scriptHasFourthCoordinate(d.scriptCode);
}

// Le geometrie della Library che non sono R3, coi nomi delle loro cartelle.
// S1xS1xR e S1xS1xS1 sono piatte, ma non sono R3: le loro superfici non sono
// immerse in R3 (oggi hanno tutte la P).
QString MainWindow::itemGeometry(const LibraryItem &d, const QString &path)
{
    if (!d.space.isEmpty()) return d.space.compare(QLatin1String("R3"), Qt::CaseInsensitive) == 0 ? QString() : d.space;
    static const QStringList geometries = { QStringLiteral("H2xR"), QStringLiteral("H3"), QStringLiteral("NIL"),
                                            QStringLiteral("S1xS1xR"), QStringLiteral("S1xS1xS1"), QStringLiteral("S2xR"),
                                            QStringLiteral("S2xS1"), QStringLiteral("S3"), QStringLiteral("SL(2,R)"),
                                            QStringLiteral("SOL") };
    const LibraryFolders::Branch branch = LibraryFolders::branchOf(path);
    if (path.isEmpty() || branch == LibraryFolders::Branch::None) return QString();
    // Le cartelle dentro il ramo, non quelle sopra la libreria.
    const QString folders = QDir(LibraryFolders::branchDir(branch)).relativeFilePath(QFileInfo(path).path());
    for (const QString &folder : folders.split(QLatin1Char('/'), Qt::SkipEmptyParts))
        for (const QString &geometry : geometries)
            if (folder.compare(geometry, Qt::CaseInsensitive) == 0) return geometry;
    return QString();
}

bool MainWindow::itemIsSphericalNative(const LibraryItem &d, const QString &path)
{
    return !d.isImplicitMode && d.geoDU.trimmed().isEmpty() && d.geoDV.trimmed().isEmpty()
           && itemGeometry(d, path) == QLatin1String("S3") && itemHasP(d);
}

void MainWindow::refreshSphericalNativeObjects()
{
    GLWidget *gl = ui->glWidget;
    if (!gl) return;
    const bool s3 = m_sceneSpace == SceneSpace::SpaceS3;
    for (int k = 1; k < gl->objectCount() && k < int(m_objectSessions.size()); ++k) {
        gl->setObjectSphericalNative(k, s3 && m_objectSessions[k].sphericalNative);
    }
}

bool MainWindow::refuseSceneObjectP(bool givesP, bool fromScript)
{
    GLWidget *gl = ui->glWidget;
    if (!givesP || !gl || !sceneStarted() || sceneIs4D()) return false;
    const int k = gl->selectedObject();
    if (k <= 0 || k >= int(m_objectSessions.size()) || m_objectSessions[k].enteredWithP) return false;
    InputValidator::showSceneObjectPError(this,
        sceneSpaceCurved() ? QStringLiteral("This scene is %1, a 3D space").arg(curvedSceneAdjective())
                           : QStringLiteral("This scene is R³"),
        fromScript);
    return true;
}

void MainWindow::showSceneSpaceMenu()
{
    QMenu menu(this);
    connect(menu.addAction(QStringLiteral("R³")), &QAction::triggered, this,
            [this]() { startScene(SceneSpace::Space3D); });
    connect(menu.addAction(QStringLiteral("4D")), &QAction::triggered, this,
            [this]() { startScene(SceneSpace::Space4D); });
    connect(menu.addAction(QStringLiteral("H³")), &QAction::triggered, this,
            [this]() { startScene(SceneSpace::SpaceH3); });
    connect(menu.addAction(QStringLiteral("S³")), &QAction::triggered, this,
            [this]() { startScene(SceneSpace::SpaceS3); });
    menu.exec(m_btnScene->mapToGlobal(QPoint(0, 0)) - QPoint(0, menu.sizeHint().height()));
}

// LA SCENA PARTE VUOTA (decisione dell'utente, 2026-11-08): l'ambiente non ha
// superficie -- e' la camera coi suoi path e le sue rotazioni, lo sfondo, il
// suono, l'osservatore e la luce 4D (in H3 lo spazio stesso) -- e tutto il
// resto e' fatto di oggetti (Add to Scene). Prima, in 3D e 4D, la superficie a
// schermo diventava l'ambiente: si portava dietro le sue regole (niente ray
// marching in 4D, niente P in 3D, gli oggetti parametrici rigidi solo con
// l'ambiente in ray marching) e a scena costruita non si poteva piu' cambiare.
// H3 partiva gia' vuota.
void MainWindow::startScene(SceneSpace space)
{
    if (!isSceneEmpty()) {
        InputValidator::showSceneNotice(this,
            space == SceneSpace::SpaceH3
                ? QStringLiteral("In a hyperbolic scene the environment is the space itself, so the scene starts empty.")
            : space == SceneSpace::SpaceS3
                ? QStringLiteral("In a spherical scene the environment is the space itself, so the scene starts empty.")
                : QStringLiteral("A scene starts empty: its environment is the camera, the background and the "
                                 "sound, and everything else is added as objects."),
            QStringLiteral("Press NEW first, then Scene."));
        return;
    }
    // L'ambiente vuoto e' sempre quello parametrico: il ray marching vuoto
    // marcerebbe lo stesso tutto lo schermo, e la sua linguetta ne farebbe un
    // ambiente "in ray marching". Gli stessi due gesti a mano: la linguetta
    // parametrica, poi NEW.
    if (implicitMode()) {
        if (!confirmDiscardUnsaved(ScopeScene)) return;
        ui->tabModeSelector->setCurrentIndex(0);
        resetScene(0, /*loadDefaultSurface=*/false);
        updateMeshScopeEnabled();
    }
    // Sulla scena vuota si puo' avviare un path 4D o dare velocita' 4D al GO
    // prima di Scene.
    if (space == SceneSpace::SpaceH3 || space == SceneSpace::SpaceS3) stopEnvironment4DMotions();
    setSceneSpace(space);
    // La luce della scena la decide la prima superficie (addShapeObject), se non
    // la si sceglie prima.
    m_scene.lightStyle = SurfaceObject::kLightUnset;
    ui->glWidget->setLightStyle(m_scene.lightStyle);
    refreshLightStyleUi();
    // Il selettore ora si vede anche con il solo ambiente, e al primo avvio
    // nessun load ha ancora scritto il suo testo e l'elenco che apre il suo menu.
    refreshObjectsUi();
}

void MainWindow::stopEnvironment4DMotions()
{
    // In H3 il 4D non c'e' (selectedRotates4D), e i tasti di questi moti stanno
    // per spegnersi: si fermano qui. Le velocita' sono del selezionato, l'ambiente.
    if (pathRunning(CameraPaths::Path4D)) {
        m_paths->stop(CameraPaths::Path4D);
        ui->btnDeparture->setText(QStringLiteral("DEPARTURE"));
        if (!pathRunning(CameraPaths::Path3D)) ui->glWidget->setPathAnimating(false);
    }
    ui->glWidget->setOmegaSpeed(0.0f);
    ui->glWidget->setPhiSpeed(0.0f);
    ui->glWidget->setPsiSpeed(0.0f);
    refreshRotationSpeedLabels();
}

// IL MENU DELLO SPAZIO A SCENA AVVIATA: le voci del tasto Scene, con lo spazio
// di adesso spuntato. Fra 3D, H³ e S³ la voce di un altro cambia lo spazio
// (switchSceneSpace); il 4D non entra e non esce, il tooltip dice perche'.
void MainWindow::showSceneSpaceSwitchMenu()
{
    if (!m_btnSceneSpace) return;
    const SceneSpace current = shownSceneSpace();
    QMenu menu(this);
    menu.setToolTipsVisible(true);
    const auto add = [&](const QString &text, SceneSpace space) {
        QAction *action = menu.addAction(text);
        action->setCheckable(true);
        action->setChecked(space == current);
        const bool usable = space == current || (current != SceneSpace::Space4D && space != SceneSpace::Space4D);
        action->setEnabled(usable);
        if (!usable)
            action->setToolTip(current == SceneSpace::Space4D
                                   ? QStringLiteral("A 4D scene stays 4D: its objects live in four dimensions.")
                                   : QStringLiteral("A 4D scene has objects of its own: press NEW, then Scene, "
                                                    "and choose 4D."));
        connect(action, &QAction::triggered, this, [this, space]() { switchSceneSpace(space); });
    };
    add(QStringLiteral("R³"), SceneSpace::Space3D);
    add(QStringLiteral("4D"), SceneSpace::Space4D);
    add(QStringLiteral("H³"), SceneSpace::SpaceH3);
    add(QStringLiteral("S³"), SceneSpace::SpaceS3);
    menu.exec(m_btnSceneSpace->mapToGlobal(QPoint(0, 0)) - QPoint(0, menu.sizeHint().height()));
}

MainWindow::SceneSpace MainWindow::shownSceneSpace() const
{
    if (m_sceneSpace != SceneSpace::None) return m_sceneSpace;
    return sceneIs4D() ? SceneSpace::Space4D : SceneSpace::Space3D;
}

QString MainWindow::sceneRefusesCurved(SceneSpace space) const
{
    GLWidget *gl = ui->glWidget;
    const bool spherical = space == SceneSpace::SpaceS3;
    const QString spaceName = spherical ? QStringLiteral("spherical") : QStringLiteral("hyperbolic");
    // Le regole di Add to Scene (addShapeToScene): niente Cross Section, solo
    // superfici di R3, niente P. Add to Scene le applica gia' in 3D, ma una
    // scena 3D aperta dal file non passa da li'. Geometria e P si leggono
    // dalla voce della Library (la Shape da cui l'oggetto e' entrato, o la
    // "source" del file di scena, anche un record): il record dell'oggetto non
    // porta la chiave "space".
    for (int k = 1; k < gl->objectCount() && k < int(m_objectSessions.size()); ++k) {
        const QString name = m_objectSessions[k].name;
        // In S3 la Cross Section resta: la taglia la sfera (kCrossSectionS3).
        if (gl->objectUsesCrossSection(k) && !spherical)
            return QStringLiteral("%1 is a cross section: a slice of a 4D shape has no meaning in %2 "
                                  "space.").arg(name, spaceName);
        // Una superficie di S3 in H3: anche senza la sua voce della Library.
        if (m_objectSessions[k].sphericalNative && !spherical)
            return QStringLiteral("%1 is a surface of spherical space: its points are already in S³, and a %2 scene "
                                  "only takes surfaces of R³.").arg(name, spaceName);
        const QString path = m_objectSessions[k].libraryPath;
        const LibraryItem *item = m_libraryManager.getSurfaceByPath(path);
        if (!item) item = m_libraryManager.getMotionByPath(path);
        if (!item) continue;
        const QString geometry = itemGeometry(*item, path);
        if (spherical && itemIsSphericalSection(*item, path)) continue;   // scritta per S3
        if (m_objectSessions[k].sphericalNative && spherical) continue;   // una superficie di S3
        if (geometry == QLatin1String("H3") && !spherical)
            return QStringLiteral("%1 is defined in hyperbolic space: its picture is already a Poincare ball, "
                                  "and in H³ it would be carried into hyperbolic space a second time.").arg(name);
        if (!geometry.isEmpty())
            return QStringLiteral("%1 is defined in %2 geometry, not in R³: a %3 scene only takes "
                                  "surfaces of R³.").arg(name, geometry, spaceName);
        if (itemHasP(*item))
            return QStringLiteral("%1 has a P coordinate: a %2 scene is a 3D space, and objects with a P "
                                  "coordinate can only be in 4D scenes.").arg(name, spaceName);
    }
    return QString();
}

// IL CAMBIO DI SPAZIO DI UNA SCENA AVVIATA (richiesta dell'utente,
// 2026-11-16): R3 <-> H3 con gli oggetti dentro, la stessa scena piatta e
// curva; dal 2026-12-01 anche S3, con R3 e con H3. Quasi tutto passa da se':
// posizioni, scale e path degli oggetti sono in unita' della scena in tutti e
// tre (negli spazi curvi la carta esponenziale nel centro), gli shader si
// ricompilano (GLWidget::setHyperbolicSpace, setSphericalSpace) e il Save
// scrive lo spazio. Non passa da se' la camera, che negli spazi curvi e'
// un'isometria: la porta GLWidget (cameraPlacement, carryCameraTo), con
// quella d'apertura del RESET View. Lo stato di uno spazio curvo (raggio; in
// S3 la nebbia, le celle del reticolo e le loro parti) uscendo resta da parte
// e rientrando torna (m_h3SceneMemory, m_s3SceneMemory); il resto del reticolo
// e' della scena e passa. Entrare in H3 o in S3 ha le regole delle loro scene
// (sceneRefusesCurved; in S3 niente ray marching). Il 4D resta fuori: ha
// regole sue (la P, il ray marching), e i suoi oggetti negli altri spazi non
// entrerebbero.
void MainWindow::switchSceneSpace(SceneSpace space)
{
    GLWidget *gl = ui->glWidget;
    if (!gl || m_isRecording || !sceneStarted()) return;
    const SceneSpace from = shownSceneSpace();
    const auto switchable = [](SceneSpace s) {
        return s == SceneSpace::Space3D || s == SceneSpace::SpaceH3 || s == SceneSpace::SpaceS3;
    };
    if (space == from || !switchable(space) || !switchable(from)) return;
    const auto curved = [](SceneSpace s) { return s == SceneSpace::SpaceH3 || s == SceneSpace::SpaceS3; };
    const bool toCurved = curved(space);
    const bool fromCurved = curved(from);
    const QString spaceText = space == SceneSpace::SpaceS3 ? QStringLiteral("S³") : QStringLiteral("H³");
    // Sull'ambiente: e' lui la camera, i suoi moti e il suo cielo. La
    // selezione torna com'era alla fine.
    const int selected = gl->selectedObject();
    selectSceneObject(0);
    if (toCurved) {
        QString reason = sceneRefusesCurved(space);
        QString way = QStringLiteral("Remove it from the scene, then choose %1 again.").arg(spaceText);
        // Un ambiente con una superficie (le scene di prima che partissero
        // vuote): negli spazi curvi l'ambiente e' lo spazio stesso.
        if (reason.isEmpty() && !isSceneEmpty()) {
            reason = QStringLiteral("The environment of this scene has a surface of its own: in %1 the environment "
                                    "is the %2 space itself.")
                         .arg(spaceText, space == SceneSpace::SpaceS3 ? QStringLiteral("spherical")
                                                                       : QStringLiteral("hyperbolic"));
            way = QStringLiteral("Build the scene again: NEW, then Scene and %1, and add its objects.").arg(spaceText);
        }
        if (!reason.isEmpty()) {
            selectSceneObject(selected);
            InputValidator::showSceneNotice(this, reason, way);
            return;
        }
        stopEnvironment4DMotions();
    }
    // VERSO R3 restano fuori le Cross Section di S3 (itemIsSphericalSection):
    // tagliate dall'iperpiano non dicono nulla; e le superfici di S3
    // (itemIsSphericalNative): il loro punto e' di S3. Verso H3 le ferma gia'
    // sceneRefusesCurved.
    if (space == SceneSpace::Space3D) {
        for (int k = 1; k < gl->objectCount() && k < int(m_objectSessions.size()); ++k) {
            const bool native = m_objectSessions[k].sphericalNative;
            if (!m_objectSessions[k].sphericalSection && !native) continue;
            selectSceneObject(selected);
            InputValidator::showSceneNotice(this,
                (native ? QStringLiteral("%1 is a surface of spherical space: its points are already in S³, and R³ "
                                         "only takes surfaces of R³.")
                        : QStringLiteral("%1 is a cross section written for spherical space, where the sphere itself cuts "
                                         "the 4D shape: in R³ it would be cut flat.")).arg(m_objectSessions[k].name),
                QStringLiteral("Remove it from the scene, then choose R³ again."));
            return;
        }
    }
    // Il volo della guida libera e' scritto nello spazio di prima: la camera
    // resta dov'e' (la porta carryCameraTo), il volo no.
    releaseDriveCamera();
    // La camera di adesso e quella d'apertura, nello spazio di partenza (in R3
    // quella esatta, se la Framing libera non la sapeva dire).
    QMatrix4x4 camera = gl->cameraPlacement();
    QMatrix4x4 start = fromCurved             ? gl->curvedPlacement(gl->curvedStartCamera())
                       : m_startCameraPlacement ? *m_startCameraPlacement
                                                : GLWidget::framingPlacement(m_startFraming);
    // Lo stato dello spazio curvo che si lascia, messo da parte (il raggio; in
    // S3 la nebbia, le celle del reticolo e le loro parti).
    const double radius = fromCurved ? gl->curvatureRadius() : 0.0;
    if (fromCurved) {
        QJsonObject state;
        writeCurvedSpaceState(state);
        (from == SceneSpace::SpaceS3 ? m_s3SceneMemory : m_h3SceneMemory) = state;
    }
    // Da S3 i path degli oggetti tornano a t = 0 e si fermano, e gli oggetti
    // vanno alla posizione equivalente piu' vicina al centro: numeri che
    // valgono anche in 3D e in H3 (decisione dell'utente, 2026-12-07).
    if (from == SceneSpace::SpaceS3) gl->leaveSphericalObjects();
    // IL RETICOLO E' DELLA SCENA (decisione dell'utente, 2026-11-16):
    // setSceneSpace non lo tocca, e acceso, densita', spessore e colore
    // passano allo spazio nuovo, {4,3,5} in H3, quello scelto in S3 e {4,3,4}
    // in R3. La densita' della scena e' la portata di H3 e R3; quella di S3
    // (in quante parti si dividono le celle) e' sua, e resta da parte con le
    // celle (decisione dell'utente, 2026-12-02).
    setSceneSpace(space);
    if (toCurved) {
        // setSceneSpace ha messo i default dello spazio; ora il suo stato
        // messo da parte, poi la camera, che col raggio decide dove arriva in raggi.
        QJsonObject &memory = space == SceneSpace::SpaceS3 ? m_s3SceneMemory : m_h3SceneMemory;
        applyCurvedSpaceState(memory);
        memory = QJsonObject();
    }
    // LA CAMERA E QUELLA D'APERTURA NELLO SPAZIO NUOVO (decisione dell'utente,
    // 2026-12-06): stessa direzione e stessi assi, alla distanza dal centro a
    // cui cio' che sta al centro ha la stessa grandezza sullo schermo
    // (GLWidget::placementKeepingCentreSize), col raggio di prima e di adesso.
    {
        const auto kind = [](SceneSpace s) {
            return s == SceneSpace::SpaceS3   ? GLWidget::SpaceKind::Spherical
                   : s == SceneSpace::SpaceH3 ? GLWidget::SpaceKind::Hyperbolic
                                              : GLWidget::SpaceKind::Flat;
        };
        const double newRadius = toCurved ? gl->curvatureRadius() : 0.0;
        camera = GLWidget::placementKeepingCentreSize(camera, kind(from), radius, kind(space), newRadius);
        start = GLWidget::placementKeepingCentreSize(start, kind(from), radius, kind(space), newRadius);
    }
    if (toCurved) {
        gl->setCurvedStartPlacement(start);
        m_startCameraPlacement.reset();
        clampHyperbolicObjectScales();
    } else {
        // In R3 il RESET View torna alla camera d'apertura: libera, o esatta
        // quando la libera non ci arriva (l'alto lungo z dei path).
        m_startFraming = GLWidget::placementFraming(start, m_startFraming);
        if (GLWidget::freeCameraReaches(start)) m_startCameraPlacement.reset();
        else m_startCameraPlacement = start;
        // Il lato del {4,3,4}: gli angoli del cubo centrale restano dove
        // erano nello spazio curvo col suo raggio.
        gl->setFlatLatticeSide(GLWidget::flatLatticeSideForRadius(radius, from == SceneSpace::SpaceS3));
    }
    gl->carryCameraTo(camera);
    // Tornando in S3 ripartono i path fermati uscendo.
    if (space == SceneSpace::SpaceS3) gl->resumeSphericalObjectPaths();
    selectSceneObject(selected);
    // Il dock con lo stato dello spazio nuovo: raggio, nebbia e reticolo; il
    // master e il tempo con i path fermati o ripartiti.
    refreshObjectsUi();
    updateMasterButtonState();
    refreshSceneTime();
    // Lo spazio e' della scena: da salvare.
    m_sceneObjectsChanged = true;
}

// IL CLIC SU UNA SHAPE O SU UN RECORD A SCENA AVVIATA: avviso, e la scena
// resta. L'ambiente non ha superficie da sostituire, e il load riscriverebbe
// la scena intera; la Shape entra con Add to Scene (prima, in 3D e 4D, il clic
// cambiava l'ambiente e toglieva gli oggetti; in H3 si rifiutava gia').
bool MainWindow::refuseLoadInScene(QTreeWidgetItem *item)
{
    if (m_sceneSpace == SceneSpace::None) return false;
    const QString path = item->toolTip(0);
    const bool shape = m_libraryManager.getSurfaceByPath(path) != nullptr;
    if (!shape && !m_libraryManager.getMotionByPath(path)) return false;
    InputValidator::showSceneNotice(this,
        shape ? QStringLiteral("In a scene a shape is added as an object: right-click it and choose Add to Scene.")
              : QStringLiteral("A record can't be loaded into a scene: its shape can, right-click it in Shapes and "
                               "choose Add to Scene."),
        QStringLiteral("Press NEW to leave this scene."));
    return true;
}

bool MainWindow::sceneEnvironmentSelected() const
{
    return sceneStarted() && ui->glWidget && ui->glWidget->selectedObject() == 0;
}

bool MainWindow::selectedObjectFixed() const
{
    return sceneStarted() && ui->glWidget && ui->glWidget->selectedObject() > 0
           && ui->glWidget->selectedObjectFixed();
}


// I DOCK SULL'AMBIENTE DI UNA SCENA: senza superficie, quello che si puo' usare
// e' cio' che resta all'ambiente (camera, path, rotazioni, sfondo, suono). Il
// resto lo spegne gia' il gate della scena vuota (applyEmptySceneGating: resa,
// passi, mesh, FOV, Border); qui le equazioni, che a scena vuota restano
// scrivibili perche' da li' si riparte con un Run, e il bersaglio della
// texture, che sull'ambiente e' solo lo sfondo. Le costanti A..F restano
// (updateConstantsUIState): i path della camera le usano.
// QUASI LO STESSO su un OGGETTO FISSO (SurfaceObject::fixed), che e' parte
// dell'ambiente: equazioni spente, e in piu' GO e velocita' di rotazione spenti
// (non ha moti propri) e i comandi di aspetto spenti come sull'ambiente, dal
// gate della scena vuota (applyEmptySceneGating, dentro updateRenderState, che
// qui si rifa' quando la selezione entra o esce da un fisso). La sua TEXTURE
// resta sua e modificabile (il bersaglio Surface, i colori, la Library).
// Posizione, finestra, path e Remove li spegne il dock Objects
// (refreshObjectsUi, refreshSceneTimeSlider, refreshPathControls).
void MainWindow::applySceneEnvironmentGating()
{
    if (!ui->glWidget || !ui->panelEquations || !ui->radioBackground || !ui->radioSurface) return;
    const bool environment = sceneEnvironmentSelected();
    const bool fixed = selectedObjectFixed();
    const bool locked = environment || fixed;
    ui->panelEquations->setEnabled(!locked);
    ui->panelEquations->setToolTip(environment
        ? QStringLiteral("The environment of a scene has no surface. To add one, right-click a Shape "
                         "in the Library and choose Add to Scene.")
        : fixed ? QStringLiteral("This object is fixed, part of the environment. To change it, uncheck Fixed "
                                 "in the Objects dock.")
                : QString());
    // La TEXTURE di un oggetto fisso resta sua e modificabile (decisione
    // dell'utente, 2026-11-15): il bersaglio va allo sfondo solo sull'ambiente.
    for (QRadioButton *r : { ui->radioSurface, ui->radioBorder }) {
        if (!r) continue;
        // Border ha la sua regola (a scena vuota e' spento): si riaccende
        // solo Surface, e Border lo rimette a posto updateRenderState.
        if (environment || (fixed && r == ui->radioBorder)) r->setEnabled(false);
        else if (r == ui->radioSurface) r->setEnabled(true);
    }
    if (ui->radioSurface)
        ui->radioSurface->setToolTip(environment
            ? QStringLiteral("The environment of a scene has no surface: its texture is the background.")
            : QString());
    // LO SFONDO E' DELL'AMBIENTE (chiesto dall'utente, 2026-12-13): con un
    // oggetto selezionato il radio Background e' spento, e il bersaglio passa
    // alla sua superficie. Fuori dalle scene resta acceso: una superficie sola ha
    // il suo sfondo, e non c'e' un ambiente da selezionare.
    const bool background = !sceneStarted() || environment;
    ui->radioBackground->setToolTip(background ? QString()
        : QStringLiteral("The background belongs to the environment: select the Environment to edit it."));
    bool clicked = false;
    // I clic veri, per la transizione del dock (script, colori, Library).
    if (background) ui->radioBackground->setEnabled(true);
    if (environment && !editingSceneLayer()) {
        ui->radioBackground->click();
        clicked = true;
    } else if (!background && editingBackground()) {
        ui->radioSurface->click();
        clicked = true;
    }
    if (!background) ui->radioBackground->setEnabled(false);
    // GO e velocita' di rotazione del dock 3D: su un oggetto fisso spenti (le
    // 4D le spegne updateRotation4DControls, via selectedRotates4D). Nessun'altra
    // regola li tocca, quindi qui si riaccendono anche.
    for (QPushButton *b : { ui->btnStart_2, ui->btnNutationPlus, ui->btnNutationMinus, ui->btnPrecessionPlus,
                            ui->btnPrecessionMinus, ui->btnSpinPlus, ui->btnSpinMinus })
        if (b) b->setEnabled(!fixed);
    // I comandi di aspetto: entrando su un fisso li spegne applyEmptySceneGating,
    // uscendone le regole normali li riaccendono. Tutte e due dentro
    // updateRenderState, che da solo non gira a ogni selezione.
    if (fixed != m_fixedSelectionGated) {
        m_fixedSelectionGated = fixed;
        updateRenderState();
    }
    // Il clic passa da updateRenderState, che riaccende i tasti 4D senza
    // guardare i path: con un path in corsa scatti e spostamenti tornano
    // spenti qui (updateRotation4DControls -> updateViewButtonsEnabled).
    if (clicked) updateRotation4DControls();
}

// LA CASELLA FIXED del dock Objects (SurfaceObject::fixed): il blocco ferma GO
// e path e azzera le velocita' (GLWidget::setObjectFixed); qui il dock 3D lo
// mostra e i gate si rifanno (refreshObjectsUi -> applySceneEnvironmentGating).
void MainWindow::setSelectedObjectFixed(bool on)
{
    GLWidget *gl = ui->glWidget;
    const int k = gl ? gl->selectedObject() : 0;
    if (k <= 0 || gl->objectFixed(k) == on) return;
    gl->setObjectFixed(k, on);
    m_sceneObjectsChanged = true;
    refreshRotationSpeedLabels();
    if (ui->btnStart_2) ui->btnStart_2->setText(gl->isAnimating() ? "STOP" : "GO");
    refreshObjectsUi();
    updateMasterButtonState();
}

// LA GRANDEZZA D'INGRESSO: una Shape e' salvata con la camera che la inquadra, e
// da quella della scena, magari molto piu' lontana, sarebbe minuscola (Calabi-Yau
// si guarda da 7.1, il Gyroid da 36.4). Distanza e FOV dicono quanto spazio entra
// nell'altezza della finestra, in prospettiva e in ortogonale: il rapporto da'
// la stessa inquadratura in ogni ambiente.
float MainWindow::sceneFitScale(const LibraryItem &shape) const
{
    // Su un path la distanza dal centro non e' un'inquadratura. Non pathRunning:
    // il menu della Library tiene fermi i path mentre Add to Scene gira.
    if (m_scene.lastCameraMotion.startsWith(QLatin1String("path"))) return 1.0f;
    const auto visibleHeight = [](float distance, float fov) {
        return distance * std::tan(qDegreesToRadians(fov) * 0.5f);
    };
    const float own = visibleHeight(QVector3D(shape.camX, shape.camY, shape.camZ).length(),
                                    resolveSavedFov(shape.cameraFov, shape.fov3D, shape.fov4D));
    const float scene = visibleHeight(ui->glWidget->getCameraPos().length(), ui->glWidget->cameraFov());
    return own > 1e-4f && scene > 1e-4f ? scene / own : 1.0f;
}

void MainWindow::openInSphericalScene(const QString &shapePath)
{
    resetScene(0, /*loadDefaultSurface=*/false);
    updateMeshScopeEnabled();
    startScene(SceneSpace::SpaceS3);
    addShapeToScene(shapePath);
}

// LE CROSS SECTION DI S3 (ramo Scenes, scenes/S3/Cross Sections; una Shape in una
// cartella S3 di Cross Sections, o con la chiave "space"): sono
// scritte per il taglio della sfera (kCrossSectionS3), come "p = c" per una
// sfera di S3. Entrano nelle scene S3; in R3 sarebbero fette piatte senza
// senso, e restano fuori (Add to Scene e il cambio di spazio).
bool MainWindow::itemIsSphericalSection(const LibraryItem &d, const QString &path)
{
    return d.isImplicitMode && d.usesCrossSection && itemGeometry(d, path) == QLatin1String("S3");
}

// ADD TO SCENE (menu delle Shapes): la Shape come oggetto della scena a
// schermo, nell'origine. La posizione si regola dal dock Objects.
void MainWindow::addShapeToScene(const QString &shapePath)
{
    if (refusedWhileRecording()) return;   // durante il REC la scena non cambia
    if (driveRefusesSelection(-1)) return;   // l'oggetto nuovo sarebbe selezionato
    const LibraryItem *shape = m_libraryManager.getSurfaceByPath(shapePath);
    if (!shape || shape->name.isEmpty()) return;
    LibraryItem entering = *shape;
    // Scritta per S3: lo dice il suo record, dovunque venga poi salvato.
    if (itemIsSphericalSection(entering, shapePath) || itemIsSphericalNative(entering, shapePath)) entering.space = QStringLiteral("S3");
    const LibraryItem *d = &entering;
    // In H3 entrano mesh e ray marching (GLWidget::hyperbolicObject), ma non
    // le Cross Section (decisione dell'utente, 2026-11-13): la fetta di
    // un'ipersuperficie di R4 a una quota p non ha un senso geometrico in H3,
    // che non sta in R4. Un oggetto gia' in scena non ci diventa: il cambio di
    // sotto-tab esce dalla scena (resetScene -> resetToSingleObject).
    // In S3 si' (decisione dell'utente, 2026-12-15): S3 sta in R4, e la
    // sezione e' l'ipersuperficie tagliata dalla sfera stessa (GLWidget::
    // createImplicitFragmentShader, kCrossSectionS3).
    if (m_sceneSpace == SceneSpace::SpaceH3 && d->isImplicitMode && d->usesCrossSection) {
        QMessageBox::information(this, QStringLiteral("Add to Scene"),
            QStringLiteral("Cross sections cannot be added to a %1 scene: a slice of a 4D shape has no "
                           "meaning in %1 space. Add a 3D ray marching shape.").arg(curvedSceneAdjective()));
        return;
    }
    // IN 3D E IN H3 SOLO SUPERFICI DI R3 (decisione dell'utente, 2026-11-30):
    // niente superfici di un'altra geometria (Nil, Sol, S3, H3, ...), che sono
    // il disegno di uno spazio curvo e non una superficie immersa in R3; Kerr e
    // Kruskal si' (itemGeometry). Una Shape definita in H3 e' gia' la palla di
    // Poincare' di una superficie iperbolica: in una scena H3 sarebbe portata
    // in H3 una seconda volta (2026-11-12), e dal 2026-11-30 non entra
    // nemmeno in 3D. In 4D tutto resta il disegno che e'.
    const bool scene4D = sceneIs4D();
    const QString geometry = itemGeometry(*d, shapePath);
    const bool sphericalSection = itemIsSphericalSection(*d, shapePath);
    if (sphericalSection && !scene4D && m_sceneSpace != SceneSpace::SpaceS3) {
        QMessageBox::information(this, QStringLiteral("Add to Scene"),
            QStringLiteral("This cross section is written for spherical space, where the sphere itself cuts "
                           "the 4D shape: it can be added to an S³ scene."));
        return;
    }
    // UNA SUPERFICIE DI S3 (itemIsSphericalNative) entra nelle scene S3: il suo
    // punto e' gia' di S3, e la scena non lo porta dentro una seconda volta.
    const bool sphericalNative = itemIsSphericalNative(*d, shapePath);
    const bool nativeHere = sphericalNative && m_sceneSpace == SceneSpace::SpaceS3;
    if (!scene4D && !geometry.isEmpty() && !sphericalSection && !nativeHere) {
        QMessageBox::information(this, QStringLiteral("Add to Scene"),
            (geometry == QLatin1String("H3")
                 ? QStringLiteral("This shape is defined in hyperbolic space: its picture is already a Poincare ball, "
                                  "not a surface of R³.")
                 : QStringLiteral("This shape is defined in %1 geometry, not in R³.").arg(geometry))
                + (sphericalNative
                       ? QStringLiteral(" Its points are already in spherical space: it can be added to an S³ scene "
                                        "or to a 4D scene.")
                       : QStringLiteral(" R³, hyperbolic and spherical scenes only take surfaces of R³: it can be added "
                                        "to a 4D scene.")));
        return;
    }
    // SCENA 3D O 4D (decisione dell'utente, 2026-11-08): in 3D oggetti 3D e
    // ray marching (le Cross Section tagliate tutte dalla stessa quota p,
    // girate dalle rotazioni 4D), con le parametriche rigide; in 4D solo
    // parametriche, 3D e 4D. Prima in 4D entravano anche i ray marching 3D.
    if (scene4D && d->isImplicitMode) {
        QMessageBox::information(this, QStringLiteral("Add to Scene"),
            QStringLiteral("This scene is 4D: ray marching shapes, cross sections included, can only be "
                           "added to R³ scenes."));
        return;
    }
    // La P anche di uno script col campo P vuoto (itemHasP): l'avviso lo dice,
    // perche' nei campi non si vede.
    if (!scene4D && !nativeHere && itemHasP(*d)) {
        const QString fromScript = loadsFromScript(*d)
            ? QStringLiteral(" This shape's script gives one: the fourth component of its vec4.")
            : QString();
        QMessageBox::information(this, QStringLiteral("Add to Scene"),
            (sceneSpaceCurved()
                 ? QStringLiteral("This scene is %1, a 3D space: objects with a P coordinate can only "
                                  "be added to 4D scenes.").arg(curvedSceneAdjective())
                 : QStringLiteral("This scene is R³: objects with a P coordinate can only be added to 4D scenes."))
                + fromScript);
        return;
    }
    const int index = addShapeObject(*d, uniqueObjectName(d->name), sceneFitScale(*d));
    m_objectSessions[index].libraryPath = shapePath;
    refreshSphericalNativeObjects();
    focusLibraryPath(m_objectSessions[index].libraryPath);
    // Il messaggio della Shape (quali slider usa), una volta, al suo ingresso:
    // e' il suo caricamento. Selezionarla dopo non lo ripete (selectSceneObjectFromUi),
    // e un duplicato non e' un caricamento (duplicateSceneObject). L'oggetto
    // nuovo e' il selezionato: m_currentHintText e' gia' il suo.
    if (!m_currentHintText.isEmpty()) showSceneHint(m_currentHintText, m_currentHintSeconds);
}

int MainWindow::addShapeObject(const LibraryItem &shape, const QString &name, float scale)
{
    // LA LUCE DELLA SCENA e' una sola: la prima superficie porta quella del suo
    // tipo, Side il ray marching e Front le parametriche, e chi entra dopo prende
    // quella che trova (scelta dell'utente, 2026-12-19). Ancora da decidere vuol
    // dire nessun oggetto: il selezionato e' l'ambiente.
    if (ui->glWidget->sceneLightStyle() == SurfaceObject::kLightUnset && ui->glWidget->selectedObject() == 0) {
        m_scene.lightStyle = defaultLightStyle(shape.isImplicitMode);
        ui->glWidget->setLightStyle(m_scene.lightStyle);
    }
    const int index = addPresetAsObject(shape, name);
    m_objectSessions[index].openingScale = scale;
    // NELL'ORIGINE (decisione dell'utente, 2026-11-08): prima entrava accanto
    // agli altri, a x = 2.5 * scala * indice, e dal terzo o quarto oggetto era
    // quasi sempre fuori dall'inquadratura. L'origine e' il centro attorno a
    // cui sceneFitScale misura la distanza della camera; da li' lo si sposta
    // col dock Objects.
    ui->glWidget->setObjectPosition(QVector3D(0.0f, 0.0f, 0.0f));
    ui->glWidget->setObjectScale(scale);
    // La quota del taglio con cui la Shape e' salvata resta sua: quella della
    // scena e' comune a tutte e parte da 0 (SurfaceObject::sectionP).
    ui->glWidget->setObjectSectionP(shape.isImplicitMode && shape.usesCrossSection ? shape.crossSectionP : 0.0f);
    captureObjectStartPose();   // la posa a cui lo riporta il RESET
    m_sceneObjectsChanged = true;
    refreshObjectsUi();
    return index;
}

// UNA SCENA DAL FILE (PresetSerializer::buildSceneJson): l'ambiente col load
// dei record, poi ogni oggetto col load di una Shape come oggetto, nella sua
// posizione. Alla fine e' selezionato l'ambiente, e la scena e' "pulita".
QString MainWindow::librarySourceKey(const QString &path)
{
    const LibraryFolders::Branch branch = LibraryFolders::branchOf(path);
    if (path.isEmpty() || branch == LibraryFolders::Branch::None) return QString();
    for (const LibraryFolders::BranchInfo &info : LibraryFolders::branches())
        if (info.branch == branch)
            return QString::fromLatin1(info.folder) + QLatin1Char('/')
                   + QDir(LibraryFolders::branchDir(branch)).relativeFilePath(path);
    return QString();
}

QString MainWindow::librarySourceToPath(const QString &key)
{
    const int slash = key.indexOf(QLatin1Char('/'));
    if (slash <= 0) return QString();
    const QString folder = key.left(slash);
    for (const LibraryFolders::BranchInfo &info : LibraryFolders::branches()) {
        if (folder.compare(QString::fromLatin1(info.folder), Qt::CaseInsensitive) != 0) continue;
        const QString path = QDir::cleanPath(LibraryFolders::branchDir(info.branch)
                                             + QLatin1Char('/') + key.mid(slash + 1));
        return QFileInfo::exists(path) ? path : QString();
    }
    return QString();
}

bool MainWindow::loadSceneFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    if (root.value(QStringLiteral("type")).toString() != QLatin1String("scene")) return false;

    LibraryManager lm;
    LibraryItem env = lm.parseJsonObject(root.value(QStringLiteral("environment")).toObject(),
                                         LibraryType::Motion, path);
    if (env.name.isEmpty()) return false;
    // Un file senza la luce della scena: la decide la prima superficie, come
    // costruendola (addShapeObject). Senza superfici resta da decidere.
    if (env.lightStyle < 0) {
        const QJsonObject first = root.value(QStringLiteral("objects")).toArray().at(0).toObject();
        const QJsonObject surface = first.value(first.contains(QStringLiteral("record")) ? QStringLiteral("record")
                                                                                         : QStringLiteral("shape")).toObject();
        env.lightStyle = surface.isEmpty() ? SurfaceObject::kLightUnset
                                           : defaultLightStyle(surface.value(QStringLiteral("isImplicitMode")).toBool());
    }
    // Il record e' l'ambiente di una scena: se il cambio di modalita' resetta la
    // scena, l'item da tenere evidenziato e' la scena (m_modeSwitchSourceTree).
    // Cio' che era fermo al Save (stoppedModulesJson), dell'ambiente e di ogni oggetto.
    const QJsonArray envStopped = root.value(QStringLiteral("stopped")).toArray();
    QList<QPair<int, QJsonArray>> objectsStopped;
    m_sceneCameraStopped = envStopped.contains(QStringLiteral("camera"));
    m_loadingSceneFile = true;
    applyMotionExample(env);   // torna al solo ambiente e lo carica
    m_loadingSceneFile = false;
    m_sceneCameraStopped = false;
    // La timeline da capo.
    ui->glWidget->setSceneTime(0.0f);

    GLWidget *gl = ui->glWidget;
    // I riferimenti degli oggetti (SurfaceObject::frame), per nome: si risolvono
    // dopo, quando ci sono tutti.
    QList<QPair<int, QString>> pendingFrames;
    for (const QJsonValue &v : root.value(QStringLiteral("objects")).toArray()) {
        const QJsonObject o = v.toObject();
        // L'oggetto e' un record ("record", dal 2026-10-21: texture e moti
        // compresi); le scene di prima avevano la sola Shape ("shape").
        const bool asRecord = o.contains(QStringLiteral("record"));
        const LibraryItem shape = lm.parseJsonObject(
            o.value(asRecord ? QStringLiteral("record") : QStringLiteral("shape")).toObject(),
            asRecord ? LibraryType::Motion : LibraryType::Surface, path);
        if (shape.name.isEmpty()) continue;
        const int objIndex = addPresetAsObject(shape, o.value(QStringLiteral("name")).toString(shape.name));
        const QJsonArray stopped = o.value(QStringLiteral("stopped")).toArray();
        if (!stopped.isEmpty()) objectsStopped.append({ objIndex, stopped });
        // La sua voce nella Library, per nome (il file della scena non ha il
        // percorso della Shape): se non c'e' piu', la Library resta com'e'.
        // Il nome e' quello del record incorporato: shape.name e' il nome del
        // FILE della scena (parseJsonObject).
        const QString recordName = o.value(asRecord ? QStringLiteral("record") : QStringLiteral("shape"))
                                       .toObject().value(QStringLiteral("name")).toString();
        // Il percorso scritto nel file (dal 2026-10-27) vince sul nome.
        m_objectSessions[objIndex].libraryPath =
            librarySourceToPath(o.value(QStringLiteral("source")).toString());
        for (const LibraryBranch &b : libraryBranches()) {
            if (!m_objectSessions[objIndex].libraryPath.isEmpty()) break;
            if (b.type != LibraryType::Surface && b.type != LibraryType::Motion) continue;
            for (QTreeWidgetItemIterator it(b.tree); *it; ++it) {
                const QString ip = LibraryTreeFocus::itemPath(*it);
                if ((*it)->childCount() == 0 && !ip.isEmpty() && (*it)->text(0) == recordName) {
                    m_objectSessions[objIndex].libraryPath = ip;
                    break;
                }
            }
            if (!m_objectSessions[objIndex].libraryPath.isEmpty()) break;
        }
        const QJsonArray p = o.value(QStringLiteral("position")).toArray();
        gl->setObjectPosition(QVector3D(float(p.at(0).toDouble()), float(p.at(1).toDouble()),
                                        float(p.at(2).toDouble())));
        gl->setObjectScale(float(o.value(QStringLiteral("scale")).toDouble(1.0)));
        gl->setObjectSectionP(float(o.value(QStringLiteral("sectionP")).toDouble(0.0)));
        {
            const QJsonObject window = o.value(QStringLiteral("timeline")).toObject();
            gl->setObjectWindow(gl->selectedObject(), float(window.value(QStringLiteral("in")).toDouble(0.0)),
                                float(window.value(QStringLiteral("out")).toDouble(0.0)));
        }
        {
            const int selected = gl->selectedObject();
            const auto loadPath = [gl, selected](int kind, const QJsonArray &path) {
                if (!path.isEmpty())
                    gl->setObjectPath(selected, kind, path.at(0).toString(), path.at(1).toString(),
                                      path.at(2).toString(), path.at(3).toString());
            };
            const QJsonArray path = o.value(QStringLiteral("path")).toArray();
            loadPath(path.size() > 3 ? SurfaceEngine::ObjectPath4D : SurfaceEngine::ObjectPath3D, path);
            loadPath(SurfaceEngine::ObjectPath4D, o.value(QStringLiteral("path4D")).toArray());
            if (o.value(QStringLiteral("pathKind")).toString() == QLatin1String("path4D"))
                gl->setObjectPathKind(selected, SurfaceEngine::ObjectPath4D);
            gl->setObjectPathRunning(selected, o.value(QStringLiteral("pathRunning")).toBool(true));
            gl->setObjectPathSpeed(selected, SurfaceEngine::ObjectPath3D,
                                   o.value(QStringLiteral("pathSpeed3D")).toInt(SurfaceObject::kPathSpeedDefault));
            gl->setObjectPathSpeed(selected, SurfaceEngine::ObjectPath4D,
                                   o.value(QStringLiteral("pathSpeed4D")).toInt(SurfaceObject::kPathSpeedDefault));
        }
        applyObjectMotion(o.value(QStringLiteral("motion")).toObject());
        captureObjectStartPose();
        // Fisso (SurfaceObject::fixed): per ultimo, dopo finestra e moti, che il
        // blocco spegne (il file di un fisso non li porta comunque).
        if (o.value(QStringLiteral("fixed")).toBool()) gl->setObjectFixed(objIndex, true);
        if (o.contains(QStringLiteral("frame"))) pendingFrames.append({ objIndex, o.value(QStringLiteral("frame")).toString() });
    }
    // setObjectFrame rifiuta da se' un ciclo (file scritto a mano).
    for (const auto &pending : std::as_const(pendingFrames))
        for (int k = 1; k < gl->objectCount() && k < int(m_objectSessions.size()); ++k)
            if (m_objectSessions[k].name == pending.second) {
                gl->setObjectFrame(pending.first, k);
                break;
            }
    // La quota del taglio delle Cross Section, della scena (buildSceneJson). I
    // file di prima la portavano nel record dell'ambiente, se era una Cross
    // Section, e l'ha gia' messa il suo load.
    // Anche nella posa d'apertura, fotografata dal load dell'ambiente: e' quella
    // a cui riporta il RESET.
    if (root.contains(QStringLiteral("crossSectionP"))) {
        gl->setCrossSectionP(float(root.value(QStringLiteral("crossSectionP")).toDouble()));
        m_startFraming.crossSectionP = gl->crossSectionP();
    }
    // La scena girata con l'ambiente (GLWidget::sceneRotation), se c'e': e'
    // anche quella a cui la riporta il RESET.
    {
        const QJsonObject turn = root.value(QStringLiteral("sceneRotation")).toObject();
        GLWidget::SceneRotation r;
        const QJsonArray q = turn.value(QStringLiteral("quaternion")).toArray();
        if (q.size() == 4)
            r.rotation = QQuaternion(float(q.at(0).toDouble()), float(q.at(1).toDouble()),
                                     float(q.at(2).toDouble()), float(q.at(3).toDouble())).normalized();
        const QJsonArray a = turn.value(QStringLiteral("angles4D")).toArray();
        if (a.size() == 3)
            r.angles4D = QVector3D(float(a.at(0).toDouble()), float(a.at(1).toDouble()),
                                   float(a.at(2).toDouble()));
        gl->setSceneRotation(r);   // anche senza oggetti: gira il reticolo
        m_startSceneRotation = gl->sceneRotation();
    }
    // Il riferimento del path della camera (GLWidget::cameraPathFrame), per
    // nome dell'oggetto (unico nella scena), fisso o mobile.
    {
        const QString frame = root.value(QStringLiteral("cameraPathFrame")).toString();
        for (int k = 1; !frame.isEmpty() && k < gl->objectCount() && k < int(m_objectSessions.size()); ++k)
            if (m_objectSessions[k].name == frame) { gl->setCameraPathFrame(k); break; }
    }
    // L'ambiente e' un record incorporato, senza il percorso del suo file: lo
    // si ritrova nella linguetta Records per le equazioni (a pari equazioni
    // vince chi ha anche lo stesso messaggio). Se non c'e', resta la scena.
    m_objectSessions[0].libraryPath = path;
    m_objectSessions[0].scenePath = path;
    // Il file della scena dice da quale record viene l'ambiente, ma non e'
    // detto che sia ancora vero (scena salvata con la voce sbagliata in
    // memoria): ogni record con le stesse equazioni e' un candidato, vince
    // chi ha anche lo stesso script e lo stesso messaggio, e a parita' il
    // percorso scritto nel file.
    {
        const QString envSource = librarySourceToPath(root.value(QStringLiteral("environmentSource")).toString());
        QString best;
        int bestScore = -1;
        // Un ambiente senza geometria (solo sfondo, texture...) non viene da
        // nessun record: resta evidenziata la scena. Senza questo guard i
        // campi vuoti combaciavano con qualunque record a tubi/curve.
        const bool envHasGeometry = !(env.x.isEmpty() && env.y.isEmpty() && env.z.isEmpty()
            && env.w.isEmpty() && env.implicitEq.isEmpty() && env.crossSectionEq.isEmpty()
            && env.tubeX.isEmpty() && env.tubeY.isEmpty() && env.tubeZ.isEmpty());
        for (QTreeWidgetItemIterator it(ui->treeMotions); envHasGeometry && *it; ++it) {
            if ((*it)->childCount() != 0) continue;
            const QString itemPath = LibraryTreeFocus::itemPath(*it);
            const LibraryItem *r = m_libraryManager.getMotionByPath(itemPath);
            if (!r || r->isImplicitMode != env.isImplicitMode || r->x != env.x || r->y != env.y
                || r->z != env.z || r->w != env.w || r->implicitEq != env.implicitEq
                || r->crossSectionEq != env.crossSectionEq || r->isTube != env.isTube
                || r->tubeX != env.tubeX || r->tubeY != env.tubeY || r->tubeZ != env.tubeZ) continue;
            const int score = (r->scriptCode == env.scriptCode ? 4 : 0)
                              + (r->hintText == env.hintText ? 2 : 0)
                              + (r->filePath == envSource ? 1 : 0);
            if (score > bestScore) { bestScore = score; best = r->filePath; }
        }
        if (best.isEmpty() && envHasGeometry) best = envSource;
        if (!best.isEmpty()) m_objectSessions[0].libraryPath = best;
    }
    selectSceneObject(0);
    // Il suono dell'ambiente e' partito col suo record; ora quelli degli
    // oggetti, in parallelo.
    startObjectSounds(1);
    // Il momento pulito: la scena e' quella del file (come a fine load).
    markWholeSceneClean();
    // La posa d'apertura della SCENA e' quella fotografata dal load
    // dell'ambiente (SceneCleanGuard), prima che un suo path muova la camera:
    // rifotografarla qui, a path gia' partito, mescolava la posizione del path
    // con la direzione salvata e il RESET View guardava fuori dagli oggetti.
    // Una scena aperta da file e' una scena avviata: 3D, 4D o H3 lo dice il
    // file, e quelli di prima, senza la chiave, lo deducono dall'ambiente.
    // H3 e S3 si accendono coi loro default (setHyperbolicSpace,
    // setSphericalSpace), poi il file rimette lo stato dello spazio, il
    // reticolo e la camera.
    const QString space = root.value(QStringLiteral("space")).toString();
    if (space == QLatin1String("S3") || space == QLatin1String("H3")) {
        const bool spherical = space == QLatin1String("S3");
        setSceneSpace(spherical ? SceneSpace::SpaceS3 : SceneSpace::SpaceH3);
        applyCurvedSceneJson(root.value(spherical ? QStringLiteral("s3") : QStringLiteral("h3")).toObject());
    } else {
        const bool scene4D = space.isEmpty() ? environmentHasP() : space == QLatin1String("4D");
        setSceneSpace(scene4D ? SceneSpace::Space4D : SceneSpace::Space3D);
        // Il reticolo di una scena 3D o 4D, se il file lo ha (solo acceso).
        if (scene4D) applyHyperSceneJson(root.value(QStringLiteral("r4")).toObject());
        else applyFlatSceneJson(root.value(QStringLiteral("r3")).toObject());
    }
    // Fermo cio' che al Save era fermo, a scena completa (nessun ricalcolo
    // dopo lo riaccende).
    for (const auto &s : std::as_const(objectsStopped)) {
        selectSceneObject(s.first);
        applyStoppedModules(s.second);
    }
    selectSceneObject(0);
    applyStoppedModules(envStopped);
    // Il volo della guida libera dell'ambiente, nello spazio della scena.
    applyDriveFlight(env);
    refreshObjectsUi();
    // Il messaggio della scena: ambiente e oggetti, ciascuno col suo nome.
    showComposedObjectsHint();
    return true;
}

void MainWindow::markWholeSceneClean()
{
    GLWidget *gl = ui->glWidget;
    const int selected = gl->selectedObject();
    const VolumeTarget target = volumeTarget();
    for (int k = 0; k < gl->objectCount(); ++k) {
        if (k == selected) continue;
        selectSceneObject(k);
        markSceneClean();
    }
    selectSceneObject(selected);
    restoreVolumeTarget(target);
    markSceneClean();
    for (ObjectSession &s : m_objectSessions) s.dirtyAtClose = false;
    m_sceneObjectsChanged = false;
}

// Torna alla scena di un oggetto solo, l'ambiente (modalita' Superficie):
// prima di un load normale o di un reset, che riscrivono la scena intera.
void MainWindow::resetToSingleObject()
{
    GLWidget *gl = ui->glWidget;
    if (m_loadingAsObject) return;
    // Una scena nuova: il volo della guida libera era di quella di prima.
    releaseDriveCamera();
    setSceneSpace(SceneSpace::None);
    if (gl->objectCount() <= 1) return;
    selectSceneObject(0);
    while (gl->objectCount() > 1) removeSceneObject(gl->objectCount() - 1);
    // Un oggetto solo: niente da ricordare degli altri.
    m_sceneObjectsChanged = false;
    m_objectSessions[0].dirtyAtClose = false;
    refreshObjectsUi();
}

void MainWindow::showSelectedObject()
{
    GLWidget *gl = ui->glWidget;
    // Come nel load: i setter dei testi scrivono a segnali bloccati, e chi
    // guarda m_populatingFields sa che non e' un'azione dell'utente.
    const bool wasPopulating = m_populatingFields;
    m_populatingFields = true;

    // MODALITA' E LINGUETTE (stato + vista a segnali bloccati), poi i testi:
    // la stessa strada del load e del reset, sulla scena com'e' ora (la parte
    // dell'oggetto appena aperta, il resto invariato).
    setImplicitMode(m_scene.implicitMode);
    setCrossSectionTab(m_scene.crossSectionTab);
    const SceneState shown = m_scene;
    assignSceneTexts(shown);
    setSteps(m_scene.steps);
    applyModeDependentStepUI(m_scene.implicitMode);

    // DAL MOTORE: trasparenza, luce, colori, resa, bordo, rotazioni, mesh.
    {
        const QSignalBlocker ba(ui->alphaSlider), bl(ui->lightSlider);
        ui->alphaSlider->setValue(qRound(gl->globalAlpha() * 100.0f));
        ui->lblAlphaVal->setText(QString::number(gl->globalAlpha(), 'f', 2));
        const int light = qRound(gl->globalLightIntensity() * 100.0f);
        ui->lightSlider->setValue(light);
        ui->lblValLight->setText(QString::number(light) + " %");
    }
    syncImplicitAlphaSlider(m_scene.implicitMode, false);
    refreshRenderRadios();
    // Ray marching: marcher e spessore del guscio sono del motore dell'oggetto;
    // i comandi restavano su quelli dell'oggetto di prima.
    setMarcherUI(gl->hybridMarcher());
    showShellThickness(gl->shellThickness());
    // Col bersaglio Volume il volume del nuovo selezionato; un oggetto senza
    // dentro (una superficie parametrica) riporta il dock sullo sfondo.
    refreshVolumeTargetAvailability();
    onColorTargetChanged();
    refreshTextureCheckbox();
    updateTextureUIState(m_scene.surfaceTextureState);
    // Il bordo: SOLO la vista dello spessore. setBorderUI no: e' un setter da
    // scena nuova, che azzera lo stop manuale della texture del bordo.
    {
        const float t = gl->borderStyle().radius;
        const QSignalBlocker bb(ui->borderThicknessSlider);
        ui->borderThicknessSlider->setValue(sliderFromBorderThickness(t));
        ui->lblValBorderThickness->setText(borderThicknessText(t));
    }
    updateBorderControlsGate();
    refreshTubeControls();
    updateMeshCountControls();
    updateMeshSelectorRange();
    updateMeshScopeEnabled();
    refreshRotationSpeedLabels();
    // Il GO e' dell'oggetto: il tasto dice se ruota QUESTO.
    if (ui->btnStart_2) ui->btnStart_2->setText(gl->isAnimating() ? "STOP" : "GO");
    updateRotation4DControls();

    // COSTANTI, SCRIPT, LIBRARY, PULSANTI.
    refreshConstantSliders();
    updateConstantsUIState();
    updateScriptButtonText();
    refreshScriptEditor();
    syncTextureTreeSelection();
    // Il suono e' dell'oggetto: la Library evidenzia il SUO (o nessuno), non
    // sempre quello dell'ambiente.
    {
        const QString bg = gl->selectedObject() == 0 ? m_scene.bgTextureCode : QString();
        LibraryTreeFocus::selectSound(ui->treeSounds, m_libraryManager,
                                      m_scene.soundScriptText + "\n" + m_scene.surfaceTextureCode + "\n" + bg,
                                      m_scene.soundScriptText.trimmed().isEmpty()
                                          ? QString() : m_scene.soundLibName);
    }
    update4DButtonState();
    updateSurfaceControlsGate();
    updateMasterButtonState();

    m_populatingFields = wasPopulating;
    gl->update();
}

// ==========================================================
// DOCK OBJECTS E SELETTORE
// ==========================================================

// Il tooltip di Placed around, la parte fissa: refreshObjectsUi ci aggiunge
// perche' la casella e' spenta o quali oggetti non offre.
static QString placedAroundTip()
{
    return QStringLiteral("Where the position X, Y, Z and the path of the selected object are read from: the centre of "
                          "the scene, or the centre of another object, turned as that object is, also while it moves. "
                          "A moon placed around a planet follows the planet along its path; objects that would go "
                          "round each other in a circle are not offered.");
}

// Il tooltip di Camera path around (richiesta dell'utente, 2026-11-26: in
// Parallel Universe_frame, scena senza path della camera, qualunque scelta
// sembrava non fare niente). Il riferimento vale solo per il path 3D della
// camera, e a path fermo la camera ci entra alla partenza: setCameraPathFrame
// non la sposta, la riprende il render solo a path in corsa
// (GLWidget::refreshFramedCamera).
QString MainWindow::pathFrameToolTip() const
{
    QString tip = QStringLiteral("Where the 3D camera path X(t), Y(t), Z(t) is read from: the centre of the scene, or "
                                 "the centre of an object, turned as the object is, also while it moves. A circle around "
                                 "a torus then stays inside its tube wherever the torus is or goes. With the path "
                                 "stopped, the camera moves into the new frame at START.");
    if (!hasPath3DInput() && !pathRunning(CameraPaths::Path3D))
        tip += QStringLiteral("\n\nThis scene has no 3D camera path: the choice applies when the environment has one "
                              "(the 3D path fields, with the environment selected).");
    return tip;
}

// I CAMPI NUMERICI DEL DOCK (X, Y, Z, In, Out), su tutte le piattaforme:
// - le cifre non applicano (richiesta dell'utente, 2026-10-24: scrivendo 12
//   l'oggetto passava da 1); si applica con l'Invio o USCENDO DAL CAMPO.
//   Frecce e rotella applicano subito. Fino al 2026-11-25 l'uscita rimetteva
//   il valore di prima: il numero scritto spariva in silenzio, e un campo
//   svuotato sembrava vuoto finche' non si faceva altro (segnalato
//   dall'utente; scelto "uscire applica"). Lo spinbox, senza keyboardTracking,
//   interpreta il testo da se' all'uscita (focusOutEvent);
// - svuotato vale `emptyValue`: 0 per la posizione, "start"/"end" per In e
//   Out, 1 per la scala (le equazioni come sono scritte); senza, lo spinbox
//   lo rifiutava e rimetteva il numero di prima;
// - Esc rimette il valore applicato; mentre si scrive il campo ha il bordo
//   "non applicato" (MainWindow::markNotApplied), come i campi dei path;
// - al clic o al tocco il campo si seleziona tutto, e la prima cifra
//   sostituisce il valore. Senza, il cursore cadeva DENTRO il testo, e su un
//   testo speciale ("start"/"end" di In e Out a 0) ogni cifra dava "start2",
//   che lo spinbox rifiuta: il campo non si scriveva finche' una freccia non
//   lo portava a un numero. In coda all'evento: il clic che da' il focus posa
//   anche il cursore.
static void editLikePathFields(QDoubleSpinBox *box, double emptyValue = 0.0)
{
    box->setKeyboardTracking(false);
    class FocusRules : public QObject {
    public:
        FocusRules(QDoubleSpinBox *b, double empty) : QObject(b), box(b), emptyValue(empty) {}
        bool eventFilter(QObject *, QEvent *e) override {
            if (e->type() == QEvent::FocusOut) {
                // Prima che lo spinbox interpreti il testo: vuoto -> emptyValue.
                if (box->cleanText().isEmpty()) box->setValue(emptyValue);
                MainWindow::markNotApplied(box, false, QString());
            }
            if (e->type() == QEvent::FocusIn)
                QTimer::singleShot(0, box, [b = box]() { b->selectAll(); });
            if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(e)->key() == Qt::Key_Escape) {
                box->setValue(box->value());   // il testo torna il valore applicato
                box->selectAll();
                MainWindow::markNotApplied(box, false, QString());
                return true;
            }
            return false;
        }
        QDoubleSpinBox *box;
        double emptyValue;
    };
    box->installEventFilter(new FocusRules(box, emptyValue));
    if (QLineEdit *edit = box->findChild<QLineEdit *>()) {
        QObject::connect(edit, &QLineEdit::textEdited, box, [box, emptyValue]() {
            const bool shown = box->cleanText() == box->textFromValue(box->value())
                               || (!box->specialValueText().isEmpty() && box->value() == box->minimum()
                                   && box->text() == box->specialValueText());
            MainWindow::markNotApplied(box, !shown,
                                       QStringLiteral("Not applied yet: press Enter, or leave the field, to apply it. "
                                                      "An empty field is %1. Esc puts back the applied value.")
                                           .arg(emptyValue));
        });
    }
    QObject::connect(box, &QDoubleSpinBox::valueChanged, box,
                     [box]() { MainWindow::markNotApplied(box, false, QString()); });
}

void MainWindow::setupObjectsDock()
{
    m_dockObjects = new QDockWidget(QStringLiteral("OBJECTS"), this);
    m_dockObjects->setObjectName(QStringLiteral("dockObjects"));
    // Largo come gli altri dock (400 nel .ui): senza, le righe di campi
    // affiancati lo allargavano, e su iPhone avrebbe preso tutto lo schermo.
    m_dockObjects->setMinimumWidth(400);
    m_dockObjects->setMaximumWidth(400);
    auto *w = new QWidget(m_dockObjects);
    auto *lay = new QVBoxLayout(w);
#if !defined(Q_OS_IOS) && !defined(Q_OS_ANDROID)
    // A finestra bassa compare la barra di scorrimento (14px su desktop): il
    // contenuto, 390px al minimo, deve stare nei 386 che restano, se no compare
    // anche quella orizzontale.
    QMargins margins = lay->contentsMargins();
    margins.setRight(std::min(margins.right(), 4));
    lay->setContentsMargins(margins);
#endif

    auto *help = new QLabel(QStringLiteral("Press NEW, then Scene in the status bar, and choose R³, 4D, H³ or S³: "
                                           "the scene starts empty, with the camera, the background and the "
                                           "sound (in H³ and S³ the environment is the space itself). "
                                           "Add objects to it: right-click a Shape, then Add to Scene, or press Add for an "
                                           "empty object to write with equations or a script. A Fixed object "
                                           "becomes part of the environment, like a torus the scene is built inside. "
                                           "Click R³, H³ or S³ in the status bar to see the same scene in another space."), w);
    help->setWordWrap(true);
    lay->addWidget(help);

    // Dentro la barra di scorrimento del dock (addScrollToDock) la lista conta
    // per la sua altezza preferita, ~190px di suo: cinque righe, e la barra
    // compare solo quando serve. Lo spazio che avanza lo prende comunque lei.
    class ObjectList : public QListWidget {
    public:
        using QListWidget::QListWidget;
        QSize sizeHint() const override
        {
            return QSize(QListWidget::sizeHint().width(), fontMetrics().lineSpacing() * 5 + 2 * frameWidth());
        }
    };
    m_objectList = new ObjectList(w);
    lay->addWidget(m_objectList, 1);

    // I campi numerici: X Y Z in una riga e In Out nell'altra, anche su
    // iPhone e iPad (decisione dell'utente, 2026-11-20). Su mobile senza
    // tasti freccia (setupMobileSpinField, in fondo): coi tasti da dito del
    // selettore Multi Mesh la riga X Y Z chiedeva almeno 468px, il dock ne ha
    // 374 sull'iPad (400 meno la barra) e ~345 sul telefono, e i campi
    // stavano uno per riga. Si scrivono a tastiera; la posizione si sposta
    // anche coi tasti del dock 3D.
    QHBoxLayout *row = nullptr;
    auto fieldRow = [&](bool newGroup) {
        if (!row || newGroup) {
            row = new QHBoxLayout();
            lay->addLayout(row);
        }
        return row;
    };
    auto rowLabel = [w](const QString &text) { return new QLabel(text, w); };

    // POSIZIONE del selezionato (l'ambiente resta nell'origine: i path della
    // camera sono suoi).
    const char *axes[3] = { "X", "Y", "Z" };
    for (int i = 0; i < 3; ++i) {
        QHBoxLayout *posRow = fieldRow(i == 0);
        posRow->addWidget(rowLabel(QLatin1String(axes[i])));
        m_objectPos[i] = new QDoubleSpinBox(w);
        m_objectPos[i]->setRange(-GLWidget::kObjectPositionLimit, GLWidget::kObjectPositionLimit);
        m_objectPos[i]->setToolTip(QStringLiteral("Position of the selected object, in scene units. With a path the "
                                                  "object is drawn here plus the path X(t), Y(t), Z(t); with Placed "
                                                  "around, both are read from the centre of that object. The arrows "
                                                  "of the 3D dock move it as seen on screen, and so does dragging it "
                                                  "with the right mouse button: its centre stays under the pointer."));
        m_objectPos[i]->setSingleStep(0.1);
        m_objectPos[i]->setDecimals(2);
        m_objectPos[i]->setLocale(QLocale::c());   // il punto, come i campi delle equazioni
        posRow->addWidget(m_objectPos[i], 1);
        connect(m_objectPos[i], &QDoubleSpinBox::valueChanged, this, [this](double) {
            if (m_refreshingObjects) return;
            ui->glWidget->setObjectPosition(QVector3D(float(m_objectPos[0]->value()),
                                                      float(m_objectPos[1]->value()),
                                                      float(m_objectPos[2]->value())));
            m_sceneObjectsChanged = true;
        });
    }

    // LA SCALA del selezionato: le sue equazioni moltiplicate per questo
    // numero (il dock Equations le mostra come sono scritte: una sfera di
    // raggio 1 a scala 0.15 ha raggio 0.15 nella scena). La cambiano anche
    // rotella e pinch (GLWidget::zoomCamera); da qui lo stesso seguito
    // (scena da salvare, in H3 il limite di zoom).
    fieldRow(true)->addWidget(rowLabel(QStringLiteral("Scale")));
    m_objectScale = new QDoubleSpinBox(w);
    m_objectScale->setRange(0.01, 100.0);   // i limiti di GLWidget::setObjectScale
    m_objectScale->setDecimals(3);
    m_objectScale->setStepType(QAbstractSpinBox::AdaptiveDecimalStepType);
    m_objectScale->setLocale(QLocale::c());
    m_objectScale->setToolTip(QStringLiteral("Size of the selected object: its equations, as the Equations dock shows "
                                             "them, are multiplied by this number (a sphere of radius 1 at scale 0.15 "
                                             "has radius 0.15 in the scene). The mouse wheel and the pinch on the "
                                             "object change it too. Positions and paths are in scene units, not "
                                             "scaled."));
    row->addWidget(m_objectScale, 1);
    connect(m_objectScale, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (m_refreshingObjects) return;
        ui->glWidget->setObjectScale(float(v));
        m_sceneObjectsChanged = true;
        clampHyperbolicObjectScales();
        showObjectScale();   // il valore applicato (limiti, H3)
    });

    // TIMELINE: la finestra di comparsa del selezionato, in secondi
    // dell'orologio di scena (0 = dall'inizio / fino alla fine).
    auto makeWindowBox = [w](const QString &zeroText) {
        auto *box = new QDoubleSpinBox(w);
        box->setRange(0.0, 3600.0);
        box->setSingleStep(0.5);
        box->setDecimals(1);
        box->setSuffix(QStringLiteral(" s"));
        box->setSpecialValueText(zeroText);
        box->setLocale(QLocale::c());
        return box;
    };
    fieldRow(true)->addWidget(rowLabel(QStringLiteral("In")));
    m_objectWindowIn = makeWindowBox(QStringLiteral("start"));
    row->addWidget(m_objectWindowIn, 1);
    fieldRow(false)->addWidget(rowLabel(QStringLiteral("Out")));
    m_objectWindowOut = makeWindowBox(QStringLiteral("end"));
    row->addWidget(m_objectWindowOut, 1);
    for (QDoubleSpinBox *box : { m_objectWindowIn, m_objectWindowOut })
        box->setToolTip(QStringLiteral("In and Out count on T, the time of the environment's camera motion "
                                        "(its path or its rotations)."));

    // FISSO: il selezionato come parte dell'ambiente (SurfaceObject::fixed).
    m_objectFixed = new QCheckBox(QStringLiteral("Fixed (part of the environment)"), w);
    m_objectFixed->setToolTip(QStringLiteral("A fixed object is part of the environment: its shape, place and size cannot "
                                             "be changed, it cannot be removed, it is always in the scene and has no "
                                             "motion of its own, it turns with the world. Its texture stays yours to "
                                             "change. Uncheck to make it an ordinary object again."));
    lay->addWidget(m_objectFixed);
    connect(m_objectFixed, &QCheckBox::toggled, this, [this](bool on) {
        if (m_refreshingObjects) return;
        setSelectedObjectFixed(on);
    });

    // IL RIFERIMENTO DEL PATH 3D DELLA CAMERA (GLWidget::cameraPathFrame): il
    // centro della scena o un oggetto, fisso o mobile. Voci e scelta le scrive
    // refreshObjectsUi.
    auto *frameRow = new QHBoxLayout();
    frameRow->addWidget(rowLabel(QStringLiteral("Camera path around")));
    m_pathFrameCombo = new QComboBox(w);
    // Il tooltip si riscrive quando compare (pathFrameToolTip): dice se la
    // scena non ha un path 3D della camera, e i campi del path cambiano per
    // troppe vie per tenerlo aggiornato a ogni modifica.
    class TipOnShow : public QObject {
    public:
        TipOnShow(QWidget *widget, std::function<QString()> text) : QObject(widget), m_text(std::move(text)) {}
        bool eventFilter(QObject *o, QEvent *e) override {
            if (e->type() == QEvent::ToolTip) static_cast<QWidget *>(o)->setToolTip(m_text());
            return false;   // poi il widget lo mostra, gia' aggiornato
        }
    private:
        std::function<QString()> m_text;
    };
    m_pathFrameCombo->setToolTip(pathFrameToolTip());
    m_pathFrameCombo->installEventFilter(new TipOnShow(m_pathFrameCombo, [this] { return pathFrameToolTip(); }));
    UiStyleManager::fitComboPopupForMobile(m_pathFrameCombo);   // solo mobile
    frameRow->addWidget(m_pathFrameCombo, 1);
    lay->addLayout(frameRow);
    connect(m_pathFrameCombo, QOverload<int>::of(&QComboBox::activated), this, [this](int row) {
        if (m_refreshingObjects || !m_pathFrameCombo) return;
        ui->glWidget->setCameraPathFrame(m_pathFrameCombo->itemData(row).toInt());
        m_sceneObjectsChanged = true;
    });
    // IL RIFERIMENTO DELL'OGGETTO SELEZIONATO (SurfaceObject::frame): posizione
    // e path letti dal centro di un altro oggetto, fisso o mobile, girati come lui.
    auto *objFrameRow = new QHBoxLayout();
    objFrameRow->addWidget(rowLabel(QStringLiteral("Placed around")));
    m_objectFrameCombo = new QComboBox(w);
    m_objectFrameCombo->setToolTip(placedAroundTip());
    UiStyleManager::fitComboPopupForMobile(m_objectFrameCombo);   // solo mobile
    objFrameRow->addWidget(m_objectFrameCombo, 1);
    lay->addLayout(objFrameRow);
    connect(m_objectFrameCombo, QOverload<int>::of(&QComboBox::activated), this, [this](int row) {
        if (m_refreshingObjects || !m_objectFrameCombo) return;
        ui->glWidget->setObjectFrame(ui->glWidget->selectedObject(), m_objectFrameCombo->itemData(row).toInt());
        m_sceneObjectsChanged = true;
        refreshObjectsUi();
    });

    // Il cursore T (seekSceneTime) non sta piu' qui: e' nella barra di stato
    // (setupStatusBar), perche' serve anche fuori dalle scene.

    // IL RAGGIO DI CURVATURA (solo nelle scene H3): quanto e' curvo lo spazio
    // rispetto a cio' che contiene. Oggetti e camera restano dove sono in unita'
    // della scena.
    m_h3CurvatureRow = new QWidget(w);
    auto *curvatureRow = new QHBoxLayout(m_h3CurvatureRow);
    curvatureRow->setContentsMargins(0, 0, 0, 0);
    curvatureRow->addWidget(rowLabel(QStringLiteral("Curvature radius")));
    m_h3CurvatureSlider = new QSlider(Qt::Horizontal, m_h3CurvatureRow);
    m_h3CurvatureSlider->setRange(0, 200);
    m_h3CurvatureSlider->setPageStep(10);
    m_h3CurvatureSlider->setMinimumHeight(UiStyleManager::kSliderMinHeight);
    curvatureRow->addWidget(m_h3CurvatureSlider, 1);
    m_h3CurvatureValue = new QLabel(m_h3CurvatureRow);
    m_h3CurvatureValue->setMinimumWidth(m_h3CurvatureValue->fontMetrics().horizontalAdvance(QStringLiteral("00.00")));
    m_h3CurvatureValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    curvatureRow->addWidget(m_h3CurvatureValue);
    m_h3CurvatureRow->setToolTip(QStringLiteral(
        "Radius of curvature of the hyperbolic space, in scene units. The smaller it is, the more the "
        "geometry shows; very large, the space is almost Euclidean. Objects and camera keep their "
        "positions and sizes in scene units."));
    m_h3CurvatureRow->setVisible(false);
    lay->addWidget(m_h3CurvatureRow);
    // LA NEBBIA (solo nelle scene S3, richiesta dell'utente 2026-12-01): in S3
    // non c'e' un cielo, ogni raggio torna alla camera; la nebbia del colore
    // di fondo da' la profondita' e vela l'altra immagine degli oggetti.
    m_s3FogRow = new QWidget(w);
    auto *fogRow = new QHBoxLayout(m_s3FogRow);
    fogRow->setContentsMargins(0, 0, 0, 0);
    fogRow->addWidget(rowLabel(QStringLiteral("Fog")));
    m_s3FogSlider = new QSlider(Qt::Horizontal, m_s3FogRow);
    m_s3FogSlider->setRange(0, 100);
    m_s3FogSlider->setPageStep(10);
    m_s3FogSlider->setMinimumHeight(UiStyleManager::kSliderMinHeight);
    fogRow->addWidget(m_s3FogSlider, 1);
    m_s3FogValue = new QLabel(m_s3FogRow);
    m_s3FogValue->setMinimumWidth(m_s3FogValue->fontMetrics().horizontalAdvance(QStringLiteral("00.00")));
    m_s3FogValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    fogRow->addWidget(m_s3FogValue);
    m_s3FogRow->setVisible(false);   // stato e tooltip: refreshFogControls
    lay->addWidget(m_s3FogRow);
    // IL RETICOLO DELLA SCENA (non dell'oggetto): il {4,3,5} in H3, le sue
    // pareti, e il {4,3,4} in una scena 3D (richiesta dell'utente,
    // 2026-11-16). Un pannello come quelli del dock Render: la casella, poi
    // densita', spessore dei tubi e colore, una riga ciascuno (richiesta
    // dell'utente, 2026-11-15), e in R3 il lato. Visibile in H3 e nelle scene
    // 3D; testi, stato e tooltip: refreshLatticeControls.
    m_latticePanel = new QGroupBox(w);
    m_latticePanel->setObjectName(QStringLiteral("panelLattice"));
    auto *latticeLay = new QVBoxLayout(m_latticePanel);
    m_latticeCheck = new QCheckBox(QStringLiteral("Lattice {4,3,5}"), m_latticePanel);
    latticeLay->addWidget(m_latticeCheck);
    // Le righe del pannello: etichetta (colonna larga quanto la piu' lunga),
    // slider, valore.
    QList<QLabel *> latticeLabels;
    const auto latticeRow = [&](const QString &text, QWidget *&rowWidget) {
        rowWidget = new QWidget(m_latticePanel);
        auto *row = new QHBoxLayout(rowWidget);
        row->setContentsMargins(0, 0, 0, 0);
        auto *label = new QLabel(text, rowWidget);
        latticeLabels << label;
        row->addWidget(label);
        latticeLay->addWidget(rowWidget);
        return row;
    };
    const auto latticeSlider = [&](QHBoxLayout *row, QSlider *&slider, QLabel *&value) {
        slider = new QSlider(Qt::Horizontal, row->parentWidget());
        slider->setRange(0, 100);
        slider->setPageStep(10);
        slider->setMinimumHeight(UiStyleManager::kSliderMinHeight);
        row->addWidget(slider, 1);
        value = new QLabel(row->parentWidget());
        value->setMinimumWidth(value->fontMetrics().horizontalAdvance(QStringLiteral("00.000")));
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        row->addWidget(value);
    };
    // In S3 il reticolo regolare (le sue celle), prima della densita' che le divide.
    {
        QHBoxLayout *cellsLay = latticeRow(QStringLiteral("Cells"), m_latticeCellsRow);
        m_latticeCells = new QComboBox(m_latticeCellsRow);
        m_latticeCells->addItem(QStringLiteral("8 cubes {4,3,3}"), 8);
        m_latticeCells->addItem(QStringLiteral("24 octahedra {3,4,3}"), 24);
        m_latticeCells->addItem(QStringLiteral("120 dodecahedra {5,3,3}"), 120);
        m_latticeCells->addItem(QStringLiteral("600 tetrahedra {3,3,5}"), 600);
        UiStyleManager::fitComboPopupForMobile(m_latticeCells);   // solo mobile
        cellsLay->addWidget(m_latticeCells, 1);
        m_latticeCellsRow->setToolTip(QStringLiteral(
            "The regular tilings of spherical space, from the coarsest to the finest: the hypercube (8 cubes, three "
            "around each edge), the 24-cell (24 octahedra), the 120-cell (120 dodecahedra, the smallest cells) and "
            "the 600-cell (600 tetrahedra, five around each edge). Each fills the whole of S³ with equal cells."));
        m_latticeCellsRow->setVisible(false);
    }
    latticeSlider(latticeRow(QStringLiteral("Density"), m_latticeDensityRow), m_latticeDensity, m_latticeDensityValue);
    // I tubi in prospettiva o la gabbia uniforme (GLWidget::setSceneLatticeUniform).
    {
        QHBoxLayout *linesLay = latticeRow(QStringLiteral("Lines"), m_latticeLinesRow);
        m_latticeLines = new QComboBox(m_latticeLinesRow);
        m_latticeLines->addItem(QStringLiteral("Perspective"));
        m_latticeLines->addItem(QStringLiteral("Uniform"));
        UiStyleManager::fitComboPopupForMobile(m_latticeLines);   // solo mobile
        linesLay->addWidget(m_latticeLines, 1);
        m_latticeLinesRow->setToolTip(QStringLiteral(
            "Perspective: tubes, thinner the farther they are. Uniform: lines of the same thickness at every distance, "
            "like the beams of photocells, in the colour you choose whatever the light."));
    }
    // Lo spessore dei tubi, in unita' della scena: il raggio di curvatura non
    // lo cambia (GLWidget::setSceneLatticeThickness).
    latticeSlider(latticeRow(QStringLiteral("Thickness"), m_latticeThicknessRow), m_latticeThickness, m_latticeThicknessValue);
    // Lo spessore a livelli interi (latticeThicknessFromSlider): 1 il piu' sottile.
    m_latticeThickness->setRange(1, GLWidget::kSceneLatticeThicknessLevels);
    // Il lato del {4,3,4}, solo in R3: logaritmico, da 0.25 a 25 unita'.
    latticeSlider(latticeRow(QStringLiteral("Size"), m_latticeSideRow), m_latticeSide, m_latticeSideValue);
    m_latticeSide->setRange(0, 200);
    QHBoxLayout *colorLay = latticeRow(QStringLiteral("Color"), m_latticeColorRow);
    m_latticeColor = new QPushButton(m_latticeColorRow);
    m_latticeColor->setMinimumHeight(UiStyleManager::kSliderMinHeight / 2);
    colorLay->addWidget(m_latticeColor, 1);
    int latticeLabelWidth = 0;
    for (QLabel *label : std::as_const(latticeLabels)) {
        label->ensurePolished();
        latticeLabelWidth = qMax(latticeLabelWidth, label->sizeHint().width());
    }
    for (QLabel *label : std::as_const(latticeLabels)) label->setMinimumWidth(latticeLabelWidth);
    m_latticePanel->setVisible(false);
    lay->addWidget(m_latticePanel);
    connect(m_latticeColor, &QPushButton::clicked, this, [this]() {
        if (m_refreshingObjects || !ui->glWidget) return;
        const QColor picked = UiStyleManager::pickColor(this, ui->glWidget->sceneLatticeColor(),
                                                        QStringLiteral("Lattice colour"));
        if (!picked.isValid()) return;
        ui->glWidget->setSceneLatticeColor(picked);
        refreshLatticeControls();
        m_sceneObjectsChanged = true;
    });
    connect(m_latticeCells, QOverload<int>::of(&QComboBox::activated), this, [this](int row) {
        if (m_refreshingObjects || !ui->glWidget) return;
        ui->glWidget->setSphericalLatticeTiling(s3TilingFromCells(m_latticeCells->itemData(row).toInt()));
        refreshLatticeControls();
        m_sceneObjectsChanged = true;
    });
    connect(m_latticeLines, QOverload<int>::of(&QComboBox::activated), this, [this](int row) {
        if (m_refreshingObjects || !ui->glWidget) return;
        ui->glWidget->setSceneLatticeUniform(row == 1);
        refreshLatticeControls();
        m_sceneObjectsChanged = true;
    });
    connect(m_latticeCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (m_refreshingObjects) return;
        ui->glWidget->setSceneLattice(on);
        refreshLatticeControls();
        m_sceneObjectsChanged = true;
    });
    connect(m_latticeDensity, &QSlider::valueChanged, this, [this](int v) {
        if (m_refreshingObjects) return;
        // In S3 una tacca per livello, la densita' di S3; in 4D una per parte
        // dell'ipercubo; altrove la portata,
        // la densita' della scena.
        GLWidget *gl = ui->glWidget;
        if (m_sceneSpace == SceneSpace::SpaceS3)
            gl->setSphericalLatticeSubdivisions(
                GLWidget::sphericalLatticeSubdivisionsAtLevel(gl->sphericalLatticeTiling(), v));
        else if (m_sceneSpace == SceneSpace::Space4D)
            gl->setHyperLatticeParts(v + 1);
        else
            gl->setSceneLatticeDensity(v / 100.0);
        refreshLatticeControls();
        m_sceneObjectsChanged = true;
    });
    connect(m_latticeThickness, &QSlider::valueChanged, this, [this](int v) {
        if (m_refreshingObjects) return;
        ui->glWidget->setSceneLatticeThickness(latticeThicknessFromSlider(v));
        refreshLatticeControls();
        m_sceneObjectsChanged = true;
    });
    connect(m_latticeSide, &QSlider::valueChanged, this, [this](int v) {
        if (m_refreshingObjects) return;
        if (m_sceneSpace == SceneSpace::Space4D) ui->glWidget->setHyperLatticeSide(latticeSideFromSlider(v));
        else ui->glWidget->setFlatLatticeSide(latticeSideFromSlider(v));
        refreshLatticeControls();
        m_sceneObjectsChanged = true;
    });
    connect(m_s3FogSlider, &QSlider::valueChanged, this, [this](int v) {
        m_s3FogValue->setText(QString::number(s3FogDensityFromSlider(v), 'f', 2));
        if (m_refreshingObjects) return;
        ui->glWidget->setSphericalFogDensity(s3FogDensityFromSlider(v));
        m_sceneObjectsChanged = true;
    });
    connect(m_h3CurvatureSlider, &QSlider::valueChanged, this, [this](int v) {
        const double radius = h3CurvatureRadiusFromSlider(v);
        m_h3CurvatureValue->setText(QString::number(radius, 'f', radius < 10.0 ? 2 : 1));
        if (m_refreshingObjects) return;
        ui->glWidget->setCurvatureRadius(radius);
        clampHyperbolicObjectScales();
        // I tubi restano dello spessore scelto, salvo il tetto in raggi: con
        // la curvatura forte il valore accanto allo slider dello spessore lo dice.
        refreshLatticeControls();
        m_sceneObjectsChanged = true;
    });

    for (QDoubleSpinBox *box : { m_objectWindowIn, m_objectWindowOut }) {
        connect(box, &QDoubleSpinBox::valueChanged, this, [this](double) {
            if (m_refreshingObjects) return;
            ui->glWidget->setObjectWindow(ui->glWidget->selectedObject(),
                                          float(m_objectWindowIn->value()),
                                          float(m_objectWindowOut->value()));
            m_sceneObjectsChanged = true;
            refreshObjectsUi();
            updateMasterButtonState();
        });
    }
    // La scala dell'oggetto la cambiano rotella, pinch e Back/Forward
    // (GLWidget::zoomCamera).
    // Il segnale arriva prima del disegno: niente fotogramma oltre il limite.
    connect(ui->glWidget, &GLWidget::objectScaleChangedByUser, this, [this]() {
        m_sceneObjectsChanged = true;
        clampHyperbolicObjectScales();
        showObjectScale();
    });
    // La posizione spostata dai tasti del dock 3D (GLWidget::virtualMove) e
    // dal trascinamento col destro (GLWidget::dragObjectOnScreen).
    connect(ui->glWidget, &GLWidget::objectPositionChangedByUser, this, [this](const QVector3D &p) {
        m_sceneObjectsChanged = true;
        if (!m_objectPos[0]) return;
        m_refreshingObjects = true;
        for (int i = 0; i < 3; ++i) m_objectPos[i]->setValue(p[i]);
        m_refreshingObjects = false;
    });

    auto *btnRow = new QHBoxLayout();
    m_btnObjectAdd = new QPushButton(QStringLiteral("Add"), w);
    m_btnObjectAdd->setToolTip(QStringLiteral("A new empty object: Surface, Tube, Ray Marching or Cross Section, "
                                              "to write with equations or a script."));
    m_btnObjectDuplicate = new QPushButton(QStringLiteral("Duplicate"), w);
    m_btnObjectRemove = new QPushButton(QStringLiteral("Remove"), w);
    btnRow->addWidget(m_btnObjectAdd);
    btnRow->addWidget(m_btnObjectDuplicate);
    btnRow->addWidget(m_btnObjectRemove);
    lay->addLayout(btnRow);
    if (m_dockTabs) {
        // Sul telefono la lista resta di cinque righe, poi scorre lei. Su
        // tablet e desktop e' libera e prende lo spazio che avanza (con un
        // tetto anche li', l'avanzo finiva fra le righe: T isolata in mezzo
        // al dock).
        m_objectList->setMaximumHeight(m_objectList->fontMetrics().lineSpacing() * 5
                                       + 2 * m_objectList->frameWidth());
    }
    // Su mobile il campo senza tasti: frecce native nascoste (da dito erano
    // quasi irraggiungibili), la tastiera con l'Invio che conferma e la
    // chiude. No-op su desktop.
    for (QDoubleSpinBox *box : { m_objectPos[0], m_objectPos[1], m_objectPos[2], m_objectScale,
                                 m_objectWindowIn, m_objectWindowOut }) {
        editLikePathFields(box, box == m_objectScale ? 1.0 : 0.0);
        UiStyleManager::setupMobileSpinField(box, /*editable=*/true);
    }
    m_dockObjects->setWidget(w);

    connect(m_objectList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!m_refreshingObjects && row >= 0) selectSceneObjectFromUi(row);
    });
    connect(m_btnObjectAdd, &QPushButton::clicked, this, &MainWindow::showAddObjectMenu);
    connect(m_btnObjectDuplicate, &QPushButton::clicked, this, [this]() {
        duplicateSceneObject(ui->glWidget->selectedObject());
    });
    connect(m_btnObjectRemove, &QPushButton::clicked, this, [this]() {
        if (refusedWhileRecording()) return;   // durante il REC la scena non cambia
        const int k = ui->glWidget->selectedObject();
        if (ui->glWidget->objectFixed(k)) return;   // il tasto e' spento: un fisso non si toglie
        removeSceneObject(k);
    });
}

// IL LIMITE DI ZOOM IN H3: un oggetto entra grande al piu' ~1.75 unita'
// (l'inquadratura della sua Shape, sceneFitScale), e lo zoom si ferma quando
// sarebbe grande kH3MaxZoomRadii raggi di curvatura, ~10 raggi. Oltre, una mesh
// in float non lo rappresenta piu': in H3 le circonferenze crescono come sinh
// del raggio (con la scala 100 e il raggio 5 il toro aveva segmenti di 140000
// raggi e vertici sbagliati di mezzo raggio). Col raggio 5 e' 30 volte la
// grandezza d'ingresso, col default (2) 12; vale anche quando il raggio cambia.
// IN S3 il limite e' lo spazio: un oggetto piu' grande di pi raggi girerebbe
// attorno a S3 e si sovrapporrebbe a se stesso (la normale, r / sin r, va
// all'infinito). Con l'ingresso di ~1.75 unita', 1.6 raggi per unita' lo
// tengono sotto ~2.8 raggi (0.9 pi): col raggio di default (4) 6.4 volte la
// grandezza d'ingresso.
void MainWindow::clampHyperbolicObjectScales()
{
    if (!sceneSpaceCurved()) return;
    constexpr double kH3MaxZoomRadii = 6.0;   // volte la grandezza d'ingresso, in raggi per unita'
    constexpr double kS3MaxZoomRadii = 1.6;
    GLWidget *gl = ui->glWidget;
    const double perRadius = m_sceneSpace == SceneSpace::SpaceS3 ? kS3MaxZoomRadii : kH3MaxZoomRadii;
    const float maxZoom = float(perRadius * gl->curvatureRadius());
    for (int k = 1; k < gl->objectCount() && k < int(m_objectSessions.size()); ++k) {
        const float limit = maxZoom * m_objectSessions[k].openingScale;
        if (gl->objectScaleAt(k) > limit) gl->setObjectScaleAt(k, limit);
    }
    showObjectScale();   // il raggio di curvatura cambiato puo' averla ridotta
}

void MainWindow::showObjectScale()
{
    GLWidget *gl = ui->glWidget;
    if (!m_objectScale || !gl) return;
    const int selected = gl->selectedObject();
    const bool wasRefreshing = m_refreshingObjects;
    m_refreshingObjects = true;
    m_objectScale->setValue(gl->objectScale());
    m_refreshingObjects = wasRefreshing;
    // Come la posizione: l'ambiente e un oggetto fisso non cambiano grandezza.
    m_objectScale->setEnabled(selected > 0 && !gl->objectFixed(selected));
}

void MainWindow::refreshLatticeControls()
{
    if (!m_latticePanel || !ui->glWidget) return;
    GLWidget *gl = ui->glWidget;
    // In H3 il {4,3,5}, in S3 uno dei quattro regolari (Cells), in una scena
    // 3D il {4,3,4}: acceso, spessore e colore sono della scena, il lato solo
    // in R3. La densita' in H3 e R3 e' la portata (della scena), in S3 in
    // quante parti si dividono le celle (di S3, un livello per tacca).
    const bool h3 = m_sceneSpace == SceneSpace::SpaceH3;
    const bool s3 = m_sceneSpace == SceneSpace::SpaceS3;
    const bool flat = m_sceneSpace == SceneSpace::Space3D;
    const bool hyper = m_sceneSpace == SceneSpace::Space4D;   // l'ipercubo diviso in celle
    m_latticePanel->setVisible(h3 || s3 || flat || hyper);
    if (!h3 && !s3 && !flat && !hyper) return;
    m_latticeCheck->setText(h3 ? QStringLiteral("Lattice {4,3,5}")
                          : s3 ? QStringLiteral("Lattice ") + s3TilingSymbol(gl->sphericalLatticeTiling())
                       : hyper ? QStringLiteral("Lattice {4,3,3,4}")
                               : QStringLiteral("Lattice {4,3,4}"));
    m_latticeCheck->setToolTip(h3
        ? QStringLiteral("The walls of hyperbolic space: the regular tiling of H³ by cubes whose dihedral angles are "
                         "72 degrees, so that five of them meet around each edge (four in ordinary space). Its size "
                         "belongs to H³, not to the scene: each edge is 1.62 radii of curvature long. Switching to R³ "
                         "it becomes the flat lattice, with the same settings.")
        : s3 ? QStringLiteral("The walls of spherical space: a regular tiling of the whole of S³ by equal cells, "
                              "chosen in Cells (the hypercube by default: eight cubes, three around each edge, four in "
                              "ordinary space). Its size belongs to S³, not to the scene: the cubes' edge is π/3 radii "
                              "of curvature long (1.05). Density divides the cells into smaller ones. Like the objects, "
                              "each edge is seen twice, the other way round the great circle too.")
        : hyper ? QStringLiteral("A hypercube at the centre of the scene, divided into smaller hypercubes: a piece of the "
                                 "tiling of four-dimensional space by hypercubes, the 4D twin of the cubes of R³. It turns "
                                 "with the scene, 4D rotations included, and is projected like the objects. Lines too "
                                 "close to the 4D observer (in Stereographic, to the pole of the projection) fade away.")
        : QStringLiteral("The tiling of ordinary space by cubes, four around each edge: the flat twin of the H³ "
                         "lattice, where five meet. Its size is yours (Size). Switching to H³ it becomes the "
                         "hyperbolic lattice, with the same settings."));
    // Il pulsante mostra il colore del reticolo; a reticolo spento la riga e'
    // spenta come densita' e spessore, e il colore sbiadito.
    const QColor color = gl->sceneLatticeColor();
    m_latticeColor->setStyleSheet(QStringLiteral(
        "QPushButton { background-color: %1; border: 1px solid palette(mid); border-radius: 3px; }"
        "QPushButton:disabled { background-color: rgba(%2, %3, %4, 70); }")
        .arg(color.name()).arg(color.red()).arg(color.green()).arg(color.blue()));
    const bool on = gl->sceneLattice();
    m_latticeColorRow->setEnabled(on);
    const bool uniform = gl->sceneLatticeUniform();
    m_latticeColor->setToolTip(uniform
        ? QStringLiteral("Colour of the lattice lines, whatever the light of the scene.")
        : QStringLiteral("Colour of the lattice walls. It is the base colour: the light still shades them, as it does the "
                         "objects."));
    const QSignalBlocker linesBlocker(m_latticeLines);
    m_latticeLines->setCurrentIndex(uniform ? 1 : 0);
    m_latticeLinesRow->setEnabled(on);
    const QSignalBlocker blocker(m_latticeCheck);
    const QSignalBlocker sliderBlocker(m_latticeDensity);
    const QSignalBlocker thicknessBlocker(m_latticeThickness);
    const QSignalBlocker sideBlocker(m_latticeSide);
    m_latticeCheck->setChecked(on);
    // Il cursore della densita': in S3 una tacca per livello del reticolo
    // scelto (GLWidget::sphericalLatticeLevels), altrove 0..100.
    const S3::Tiling tiling = gl->sphericalLatticeTiling();
    if (s3) {
        m_latticeDensity->setRange(0, GLWidget::sphericalLatticeLevels(tiling) - 1);
        m_latticeDensity->setPageStep(1);
        m_latticeDensity->setValue(GLWidget::sphericalLatticeLevelOf(tiling, gl->sphericalLatticeSubdivisions()));
    } else if (hyper) {
        m_latticeDensity->setRange(0, GLWidget::kHyperLatticeMaxParts - 1);
        m_latticeDensity->setPageStep(1);
        m_latticeDensity->setValue(gl->hyperLatticeParts() - 1);
    } else {
        m_latticeDensity->setRange(0, 100);
        m_latticeDensity->setPageStep(10);
        m_latticeDensity->setValue(int(std::lround(gl->sceneLatticeDensity() * 100.0)));
    }
    // In S3 il menu delle celle, e la densita' le divide: i dodecaedri no.
    const QSignalBlocker cellsBlocker(m_latticeCells);
    m_latticeCellsRow->setVisible(s3);
    m_latticeCellsRow->setEnabled(on);
    if (s3) m_latticeCells->setCurrentIndex(m_latticeCells->findData(S3::tilingCells(tiling)));
    const bool s3Divides = S3::tilingSubdivides(tiling);
    m_latticeDensityRow->setEnabled(on && (!s3 || s3Divides));
    // La distanza raggiunta, in raggi in H3 e in unita' della scena in R3:
    // solo col reticolo acceso (chiederla genera il pezzo, che a reticolo
    // spento non serve). In H3 dipende anche dalla proiezione: la vista da
    // fuori ha il suo pezzo, piu' grande.
    // In S3 in quante parti si divide ogni spigolo delle celle. In R3 in
    // Orthogonal il reticolo e' grande quanto la finestra e la densita' ne fa
    // lo spessore, che cambia con lo zoom: nessun numero.
    const bool flatOrtho = flat && gl->projectionMode == GLWidget::Ortho4D;
    m_latticeDensityValue->setText(!on || flatOrtho ? QString()
                                   : s3 ? QString::number(gl->sphericalLatticeSubdivisions())
                                   : hyper ? QString::number(gl->hyperLatticeParts())
                                        : QString::number(h3 ? gl->hyperbolicLatticeReach() : gl->flatLatticeReach(), 'f', 1));
    m_latticeDensityRow->setToolTip(
        !on  ? QStringLiteral("Turn the Lattice on to choose its density.")
        : s3 && !s3Divides
             ? QStringLiteral("Dodecahedra can't be divided into smaller dodecahedra: the 120-cell is drawn as it is. "
                              "It is already the tiling with the smallest cells.")
        : s3 ? QStringLiteral("Lattice density: into how many parts each edge of the cells is divided, from 1 (the "
                              "regular tiling, leftmost) to %1; the number on the right. Cubes become smaller cubes "
                              "(in odd numbers of parts, so that no edge runs along the axes of the scene, where the "
                              "camera starts); tetrahedra and octahedra become smaller tetrahedra and octahedra. The "
                              "new walls are great spheres. It belongs to S³: switching space keeps it for when you "
                              "come back.")
                   .arg(GLWidget::sphericalLatticeMaxSubdivisions(tiling))
        : hyper
             ? QStringLiteral("Lattice density: into how many parts each edge of the hypercube is divided, from 1 (the "
                              "hypercube alone, leftmost) to %1 (%2 cells); the number on the right.")
                   .arg(GLWidget::kHyperLatticeMaxParts)
                   .arg(int(std::pow(GLWidget::kHyperLatticeMaxParts, 4)))
        : h3 ? QStringLiteral("Lattice density: how far the lattice reaches, in radii of curvature from the centre of "
                              "the cube around the camera (in Orthogonal, the central cube). Leftmost, that cube alone.")
        : flatOrtho
             ? QStringLiteral("In Orthogonal the lattice fills the window, around the point the camera looks at. "
                              "Lattice density: how deep it goes in front of and behind that point, from one layer of "
                              "cubes (leftmost) to as deep as the window is wide, as far as the cells allow; zooming "
                              "far out, when the cells get small, it fades away.")
             : QStringLiteral("Lattice density: how far the lattice reaches, in scene units from the centre of the cube "
                              "around the camera; it fades out towards there. Leftmost, that cube alone."));
    // Lo spessore scelto sullo slider, accanto quello disegnato: lo stesso,
    // salvo in H3 il tetto in raggi con la curvatura forte.
    m_latticeThickness->setValue(latticeSliderFromThickness(gl->sceneLatticeThickness()));
    m_latticeThicknessRow->setEnabled(on);
    // Accanto il livello disegnato (lo spessore effettivo / 0.005, almeno 1):
    // lo stesso del cursore, salvo il tetto in raggi degli spazi curvi. Solo
    // col reticolo acceso: in S3 il tetto viene dallo spigolo piu' corto, e
    // chiederlo genera il reticolo, che a reticolo spento non serve. Le linee
    // uniformi non hanno tetti: il livello scelto.
    if (!on) {
        m_latticeThicknessValue->clear();
    } else {
        const double drawnThickness = uniform ? gl->sceneLatticeThickness()
                                    : h3 ? gl->hyperbolicLatticeEffectiveThickness()
                                    : s3 ? gl->sphericalLatticeEffectiveThickness()
                                 : hyper ? gl->hyperLatticeTubeRadius()
                                         : gl->sceneLatticeThickness();
        m_latticeThicknessValue->setText(QString::number(latticeSliderFromThickness(drawnThickness)));
    }
    const QString thicknessScale = QStringLiteral(
        "Lattice thickness: the radius of the tubes, from 1, the thinnest and the default (0.005 scene units, drawn as "
        "fine lines), to 100 (0.5), in steps of 0.005 scene units.");
    m_latticeThicknessRow->setToolTip(
        !on  ? QStringLiteral("Turn the Lattice on to choose its thickness.")
        : uniform
             ? QStringLiteral("Lattice thickness: the width of the lines on the screen, the same at every distance, from "
                              "1, the thinnest and the default, to 100. It follows the height of the view: images and "
                              "videos show the lines as the screen does.")
        : h3 ? thicknessScale + QStringLiteral(" Changing the radius of curvature leaves it as it is, except that a tube "
                                               "never exceeds 0.3 radii of curvature, or it would close the cubes: the "
                                               "number on the right is the thickness actually drawn.")
        : s3 ? thicknessScale + QStringLiteral(" Changing the radius of curvature leaves it as it is, except that a tube "
                                               "never exceeds 0.3 radii of curvature, nor a fifth of the shortest edge "
                                               "drawn (smaller cells, thinner tubes), or it would close the cells: the "
                                               "number on the right is the thickness actually drawn.")
        : hyper
             ? thicknessScale + QStringLiteral(" The 4D projection enlarges the tubes with the cells, up to three times. A tube never "
                                               "exceeds a fifth of the edge of a cell: the number on the right is the "
                                               "thickness actually drawn.")
             : thicknessScale);
    // Il lato, in R3 dei cubi e in 4D dell'ipercubo (in H3 e in S3 lo fissa la geometria).
    const double side = hyper ? gl->hyperLatticeSide() : gl->flatLatticeSide();
    m_latticeSideRow->setVisible(flat || hyper);
    m_latticeSideRow->setEnabled(on);
    m_latticeSide->setValue(latticeSliderFromSide(side));
    m_latticeSideValue->setText(on ? QString::number(side, 'f', 2) : QString());
    m_latticeSideRow->setToolTip(hyper
        ? QStringLiteral("Lattice size: the edge of the whole hypercube, in scene units, from 0.25 to 25.")
        : QStringLiteral("Lattice size: the edge of the cubes, in scene units, from 0.25 to 25. Switching from H³ it is "
                         "set so that the corners of the central cube stay where they were."));
}

// LO STATO DI UNO SPAZIO CURVO, suo e non della scena: il raggio di
// curvatura; in S3 anche la nebbia, le celle del reticolo e in quante parti
// si dividono (la densita' di S3, decisione dell'utente, 2026-12-02). Lo
// scrive il Save (curvedSceneJson) e lo mette da parte il cambio di spazio
// uscendo (switchSceneSpace); lo rimettono il load e il cambio di spazio
// rientrando, a spazio gia' acceso: una chiave che manca lascia il default
// dello spazio (GLWidget::setHyperbolicSpace, setSphericalSpace).
void MainWindow::writeCurvedSpaceState(QJsonObject &json) const
{
    const GLWidget *gl = ui->glWidget;
    json["curvatureRadius"] = gl->curvatureRadius();
    if (m_sceneSpace != SceneSpace::SpaceS3) return;
    json["fog"] = gl->sphericalFogDensity();
    json["latticeCells"] = S3::tilingCells(gl->sphericalLatticeTiling());
    json["latticeSubdivisions"] = gl->sphericalLatticeSubdivisions();
}

void MainWindow::applyCurvedSpaceState(const QJsonObject &json)
{
    GLWidget *gl = ui->glWidget;
    if (!gl || !sceneSpaceCurved()) return;
    // Il raggio riscala la camera, che resta dov'e' in unita' della scena.
    if (json.contains(QStringLiteral("curvatureRadius")))
        gl->setCurvatureRadius(qBound(h3CurvatureRadiusFromSlider(0),
                                      json.value(QStringLiteral("curvatureRadius")).toDouble(),
                                      h3CurvatureRadiusFromSlider(200)));
    if (m_sceneSpace != SceneSpace::SpaceS3) return;
    if (json.contains(QStringLiteral("fog")))
        gl->setSphericalFogDensity(json.value(QStringLiteral("fog")).toDouble());
    if (json.contains(QStringLiteral("latticeCells")))
        gl->setSphericalLatticeTiling(s3TilingFromCells(json.value(QStringLiteral("latticeCells")).toInt()));
    if (json.contains(QStringLiteral("latticeSubdivisions")))
        gl->setSphericalLatticeSubdivisions(json.value(QStringLiteral("latticeSubdivisions")).toInt());
}

// IL RETICOLO DELLA SCENA nel file: acceso, densita', colore (#rrggbb) e
// spessore in unita' della scena, con le stesse chiavi nei blocchi "h3", "s3"
// e "r3". Una chiave che manca, o un colore che non e' un colore, da' il
// default; lo spessore che manca e' quello delle scene scritte prima della
// chiave, diverso per spazio (defaultThickness).
void MainWindow::writeSceneLattice(QJsonObject &json) const
{
    const GLWidget *gl = ui->glWidget;
    json["lattice"] = gl->sceneLattice();
    json["latticeDensity"] = gl->sceneLatticeDensity();
    json["latticeColor"] = gl->sceneLatticeColor().name();
    json["latticeThickness"] = gl->sceneLatticeThickness();
    if (gl->sceneLatticeUniform()) json["latticeUniform"] = true;
}

void MainWindow::applySceneLatticeJson(const QJsonObject &json, double defaultThickness)
{
    GLWidget *gl = ui->glWidget;
    gl->setSceneLattice(json.value(QStringLiteral("lattice")).toBool(false));
    gl->setSceneLatticeDensity(qBound(0.0, json.value(QStringLiteral("latticeDensity")).toDouble(1.0), 1.0));
    gl->setSceneLatticeThickness(json.value(QStringLiteral("latticeThickness")).toDouble(defaultThickness));
    gl->setSceneLatticeUniform(json.value(QStringLiteral("latticeUniform")).toBool(false));
    const QColor latticeColor(json.value(QStringLiteral("latticeColor")).toString());
    gl->setSceneLatticeColor(latticeColor.isValid() ? latticeColor : GLWidget::defaultSceneLatticeColor());
}

// LO STATO DI UNA SCENA H3 O S3 DA UN FILE (chiave "h3" o "s3",
// PresetSerializer::buildSceneJson), a spazio gia' acceso: prima lo stato
// dello spazio, col raggio che riscalerebbe la camera, poi reticolo e
// camera. Una camera che non e' un'isometria resta quella d'avvio. I comandi
// del dock seguono (il cursore del raggio e la nebbia li allinea
// refreshObjectsUi, a segnali fermi).
void MainWindow::applyCurvedSceneJson(const QJsonObject &json)
{
    GLWidget *gl = ui->glWidget;
    if (!gl || !sceneSpaceCurved()) return;
    applyCurvedSpaceState(json);
    // Lo spessore: le scene H3 di prima della chiave hanno il tubo di allora,
    // kH3LatticeTubeRadius raggi col raggio della scena (gia' letto sopra).
    applySceneLatticeJson(json, m_sceneSpace == SceneSpace::SpaceS3
                                    ? GLWidget::kSceneLatticeDefaultThickness
                                    : GLWidget::kH3LatticeTubeRadius * gl->curvatureRadius());
    const QJsonArray camera = json.value(QStringLiteral("camera")).toArray();
    if (camera.size() == 16) {
        Space4::Matrix c;
        for (int k = 0; k < 16; ++k) c.m[k / 4][k % 4] = camera.at(k).toDouble();
        gl->setCurvedCamera(c);
    }
    refreshLatticeControls();
}

// LO STATO DI UNA SCENA H3 O S3, della scena e non dell'ambiente: lo stato
// dello spazio, il reticolo e la camera, che negli spazi curvi e'
// un'isometria (la camera euclidea dell'ambiente li' non conta), in double,
// riga per riga. Lo scrive il Save (PresetSerializer::buildSceneJson).
QJsonObject MainWindow::curvedSceneJson() const
{
    QJsonObject json;
    writeCurvedSpaceState(json);
    // La densita' della scena e' la portata di H3 e R3: in S3 non conta, ma
    // il cambio di spazio la porta con se'.
    writeSceneLattice(json);
    QJsonArray camera;
    const Space4::Matrix &c = ui->glWidget->curvedCamera();
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) camera.append(c.m[i][j]);
    json["camera"] = camera;
    return json;
}

S3::Tiling MainWindow::s3TilingFromCells(int cells)
{
    switch (cells) {
    case 24: return S3::Tiling::Octahedra24;
    case 120: return S3::Tiling::Dodecahedra120;
    case 600: return S3::Tiling::Tetrahedra600;
    default: return S3::Tiling::Cubes8;
    }
}

QString MainWindow::s3TilingSymbol(S3::Tiling tiling)
{
    switch (tiling) {
    case S3::Tiling::Cubes8: return QStringLiteral("{4,3,3}");
    case S3::Tiling::Octahedra24: return QStringLiteral("{3,4,3}");
    case S3::Tiling::Dodecahedra120: return QStringLiteral("{5,3,3}");
    case S3::Tiling::Tetrahedra600: return QStringLiteral("{3,3,5}");
    }
    return QString();
}

double MainWindow::s3FogDensityFromSlider(int v)
{
    return GLWidget::kS3MaxFogDensity * double(v) / 100.0;   // 0 -> 0, 15 -> 0.3, 100 -> 2
}

int MainWindow::s3FogSliderFromDensity(double density)
{
    return qBound(0, int(std::lround(100.0 * density / GLWidget::kS3MaxFogDensity)), 100);
}

// LA RIGA DELLA NEBBIA: visibile nelle scene S3, accesa solo nella vista da
// dentro (Perspective). Da fuori (Stereographic, Orthogonal) non c'e' un
// raggio di luce lungo cui la luce si perda, e la nebbia non c'e'
// (surface.frag, sphericalFog): la riga spenta lo dice, come gli altri
// comandi che in una vista non fanno niente. Da setSceneSpace,
// refreshObjectsUi e a ogni cambio di proiezione (updateProjectionButtonText).
void MainWindow::refreshFogControls()
{
    GLWidget *gl = ui->glWidget;
    if (!m_s3FogRow || !gl) return;
    m_s3FogRow->setVisible(m_sceneSpace == SceneSpace::SpaceS3);
    const bool inside = gl->curvedView() == GLWidget::CurvedView::Inside;
    m_s3FogRow->setEnabled(inside);
    const QString about = QStringLiteral(
        "Fog of the spherical space, in the background colour. In S³ there is no sky: every ray of "
        "light comes back to the camera, so what is far away along the ray fades into the fog. The "
        "second image of each object, seen the other way round the great circle, is veiled more than "
        "the direct one. The value is how much fog per radius of curvature; 0 = no fog.");
    m_s3FogRow->setToolTip(inside ? about
                                  : about + QStringLiteral("\n\nOnly in the view from inside (Projection: Perspective): "
                                                           "seen from outside, in Stereographic and Orthogonal, there "
                                                           "is no fog."));
    // Il valore a segnali fermi: allinearlo non e' un gesto dell'utente.
    const QSignalBlocker blocker(m_s3FogSlider);
    m_s3FogSlider->setValue(s3FogSliderFromDensity(gl->sphericalFogDensity()));
    m_s3FogValue->setText(QString::number(s3FogDensityFromSlider(m_s3FogSlider->value()), 'f', 2));
}

double MainWindow::h3CurvatureRadiusFromSlider(int v)
{
    return 0.5 * std::pow(10.0, double(v) / 100.0);   // 0 -> 0.5, 100 -> 5, 200 -> 50
}

int MainWindow::h3CurvatureSliderFromRadius(double radius)
{
    return qBound(0, int(std::lround(100.0 * std::log10(radius / 0.5))), 200);
}

double MainWindow::latticeThicknessFromSlider(int v)
{
    return GLWidget::kSceneLatticeThicknessStep * std::clamp(v, 1, GLWidget::kSceneLatticeThicknessLevels);
}

int MainWindow::latticeSliderFromThickness(double thickness)
{
    return std::clamp(int(std::lround(thickness / GLWidget::kSceneLatticeThicknessStep)), 1,
                      GLWidget::kSceneLatticeThicknessLevels);
}

double MainWindow::latticeSideFromSlider(int v)
{
    return GLWidget::kFlatLatticeMinSide * std::pow(10.0, double(v) / 100.0);   // 0 -> 0.25, 100 -> 2.5, 200 -> 25
}

int MainWindow::latticeSliderFromSide(double side)
{
    return qBound(0, int(std::lround(100.0 * std::log10(side / GLWidget::kFlatLatticeMinSide))), 200);
}

// IL RETICOLO DI UNA SCENA 3D (chiave "r3" del file, PresetSerializer::buildSceneJson):
// le chiavi del reticolo della scena piu' il lato. Il Save lo scrive solo col
// reticolo acceso, cosi' una scena 3D senza reticolo resta scritta come prima.
QJsonObject MainWindow::flatSceneJson() const
{
    QJsonObject flat;
    writeSceneLattice(flat);
    flat["latticeSide"] = ui->glWidget->flatLatticeSide();
    return flat;
}

void MainWindow::applyFlatSceneJson(const QJsonObject &flat)
{
    GLWidget *gl = ui->glWidget;
    if (!gl || m_sceneSpace != SceneSpace::Space3D || flat.isEmpty()) return;
    // Senza la chiave lo spessore di default di allora (le scene di prima).
    applySceneLatticeJson(flat, GLWidget::kSceneLatticeThicknessBefore);
    gl->setFlatLatticeSide(flat.value(QStringLiteral("latticeSide"))
                               .toDouble(GLWidget::flatLatticeSideForRadius(GLWidget::kH3DefaultCurvatureRadius)));
    refreshLatticeControls();
}

// IL RETICOLO DI UNA SCENA 4D (chiave "r4"), scritto solo acceso come "r3": le
// chiavi della scena piu' il lato dell'ipercubo e in quante parti si divide.
QJsonObject MainWindow::hyperSceneJson() const
{
    QJsonObject json;
    writeSceneLattice(json);
    json["latticeSide"] = ui->glWidget->hyperLatticeSide();
    json["latticeSubdivisions"] = ui->glWidget->hyperLatticeParts();
    return json;
}

void MainWindow::applyHyperSceneJson(const QJsonObject &json)
{
    GLWidget *gl = ui->glWidget;
    if (!gl || m_sceneSpace != SceneSpace::Space4D || json.isEmpty()) return;
    applySceneLatticeJson(json, GLWidget::kSceneLatticeDefaultThickness);
    gl->setHyperLatticeSide(json.value(QStringLiteral("latticeSide")).toDouble(GLWidget::kHyperLatticeDefaultSide));
    gl->setHyperLatticeParts(json.value(QStringLiteral("latticeSubdivisions")).toInt(GLWidget::kHyperLatticeDefaultParts));
    refreshLatticeControls();
}

void MainWindow::refreshObjectsUi()
{
    if (!m_objectList || !ui->glWidget) return;
    GLWidget *gl = ui->glWidget;
    const int n = gl->objectCount();
    const int selected = gl->selectedObject();
    auto nameOf = [this](int k) {
        const QString name = k < int(m_objectSessions.size()) ? m_objectSessions[k].name : QString();
        return k == 0 ? QStringLiteral("Environment") + (name.isEmpty() ? QString() : QStringLiteral(" — ") + name)
                      : (name.isEmpty() ? QStringLiteral("Object %1").arg(k) : name);
    };
    // Nell'elenco anche la finestra della timeline, se c'e'.
    auto listText = [this, gl, &nameOf](int k) {
        QString text = nameOf(k);
        if (k > 0 && gl->objectFixed(k)) text += QStringLiteral("   (fixed)");
        if (k > 0 && gl->objectFrame(k) > 0) text += QStringLiteral("   around %1").arg(nameOf(gl->objectFrame(k)));
        const float in = gl->objectWindowIn(k), out = gl->objectWindowOut(k);
        if (k > 0 && (in > 0.0f || out > 0.0f)) {
            text += in > 0.0f && out > 0.0f ? QStringLiteral("   [%1 s - %2 s]").arg(in).arg(out)
                  : in > 0.0f              ? QStringLiteral("   [from %1 s]").arg(in)
                                           : QStringLiteral("   [until %1 s]").arg(out);
        }
        return text;
    };

    m_refreshingObjects = true;
    m_objectList->clear();
    for (int k = 0; k < n; ++k) m_objectList->addItem(listText(k));
    m_objectList->setCurrentRow(selected);
    const QVector3D p = gl->objectPosition();
    // Un oggetto fisso (SurfaceObject::fixed) non si sposta, non si toglie e
    // non ha finestra (refreshSceneTimeSlider); si copia (la copia e' libera).
    const bool fixed = gl->objectFixed(selected);
    for (int i = 0; i < 3; ++i) {
        m_objectPos[i]->setValue(i == 0 ? p.x() : i == 1 ? p.y() : p.z());
        m_objectPos[i]->setEnabled(selected > 0 && !fixed);
    }
    showObjectScale();
    loadObjectPathText();
    m_objectWindowIn->setValue(gl->objectWindowIn(selected));
    m_objectWindowOut->setValue(gl->objectWindowOut(selected));
    if (m_objectFixed) {
        m_objectFixed->setEnabled(selected > 0);
        m_objectFixed->setChecked(fixed);
    }
    // Il riferimento del path della camera: Environment e ogni oggetto, fisso o mobile.
    if (m_pathFrameCombo) {
        m_pathFrameCombo->clear();
        m_pathFrameCombo->addItem(QStringLiteral("Environment"), 0);
        for (int k = 1; k < n; ++k) m_pathFrameCombo->addItem(nameOf(k), k);
        m_pathFrameCombo->setCurrentIndex(std::max(0, m_pathFrameCombo->findData(gl->cameraPathFrame())));
        m_pathFrameCombo->setEnabled(m_pathFrameCombo->count() > 1);
    }
    // Il riferimento del selezionato: Environment e ogni altro oggetto, fisso o
    // mobile, tranne quelli che chiuderebbero un ciclo (chi gli gira gia'
    // attorno, anche attraverso altri). Spento su un fisso: la sua posa e' bloccata.
    if (m_objectFrameCombo) {
        m_objectFrameCombo->clear();
        m_objectFrameCombo->addItem(QStringLiteral("Environment"), 0);
        for (int k = 1; k < n; ++k)
            if (k != selected && gl->objectFrameAllowed(selected, k)) m_objectFrameCombo->addItem(nameOf(k), k);
        m_objectFrameCombo->setCurrentIndex(std::max(0, m_objectFrameCombo->findData(gl->objectFrame(selected))));
        m_objectFrameCombo->setEnabled(selected > 0 && !fixed && m_objectFrameCombo->count() > 1);
        // IL PERCHE' NEL TOOLTIP (richiesta dell'utente, 2026-11-26: in
        // Parallel Universe_frame, col toro selezionato, la casella era spenta
        // senza dire che la sfera gli gira gia' attorno). Spenta: il motivo;
        // accesa: gli oggetti che non offre, se ce ne sono.
        QStringList excluded;
        if (selected > 0)
            for (int k = 1; k < n; ++k)
                if (k != selected && !gl->objectFrameAllowed(selected, k)) excluded << nameOf(k);
        QString why;
        if (selected == 0) {
            why = QStringLiteral("The environment is the centre of the scene: it is not placed around anything.");
        } else if (fixed) {
            why = QStringLiteral("A fixed object has its place locked: uncheck Fixed to place it around another object.");
        } else if (n <= 2) {
            why = QStringLiteral("There is no other object in the scene to place it around.");
        } else if (!excluded.isEmpty()) {
            why = QStringLiteral("Not offered: %1, already placed around %2 (directly or through other objects), so "
                                 "%2 cannot be placed around %3.")
                      .arg(excluded.join(QStringLiteral(", ")), nameOf(selected),
                           excluded.size() == 1 ? QStringLiteral("it") : QStringLiteral("them"));
        }
        m_objectFrameCombo->setToolTip(why.isEmpty() ? placedAroundTip()
                                                     : placedAroundTip() + QStringLiteral("\n\n") + why);
    }
    // Add vale in ogni scena avviata, anche con l'ambiente selezionato.
    m_btnObjectAdd->setEnabled(sceneStarted());
    m_btnObjectDuplicate->setEnabled(selected > 0);
    m_btnObjectRemove->setEnabled(selected > 0 && !fixed);
    refreshLatticeControls();
    if (m_h3CurvatureRow) {
        m_h3CurvatureRow->setVisible(sceneSpaceCurved());
        m_h3CurvatureSlider->setValue(h3CurvatureSliderFromRadius(gl->curvatureRadius()));
        const double radius = gl->curvatureRadius();
        m_h3CurvatureValue->setText(QString::number(radius, 'f', radius < 10.0 ? 2 : 1));
    }
    refreshFogControls();
    if (m_btnObjectSelector) {
        const QString name = QFontMetrics(m_btnObjectSelector->font())
                                 .elidedText(nameOf(selected), Qt::ElideRight, 110);
        // Niente simboli fuori dal font (era "▾"): il glifo di ripiego e' piu'
        // alto, e la barra di stato cresceva di un pixel togliendolo alla grafica.
        m_btnObjectSelector->setText(QStringLiteral("%1/%2 %3").arg(selected + 1).arg(n).arg(name));
    }
    refreshDriveSelectionLock();
    m_refreshingObjects = false;
    showPathFields();
    updatePath4DControls();
    checkPath3DFields();
    refreshPathControls();
    refreshSceneTime();
    // Equazioni e bersaglio della texture: l'ambiente di una scena non ha superficie.
    applySceneEnvironmentGating();
}

bool MainWindow::pathFieldsShowObject() const
{
    return ui->glWidget && ui->glWidget->selectedObject() > 0;
}

QString *MainWindow::objectPathSlot(const QLineEdit *edit)
{
    const QLineEdit *fields3D[] = { ui->lineX_P3D, ui->lineY_P3D, ui->lineZ_P3D };
    const QLineEdit *fields4D[] = { ui->lineX_P, ui->lineY_P, ui->lineZ_P, ui->lineP_P };
    for (int i = 0; i < 3; ++i)
        if (edit == fields3D[i]) return &m_objectPathText[SurfaceEngine::ObjectPath3D][i];
    for (int i = 0; i < 4; ++i)
        if (edit == fields4D[i]) return &m_objectPathText[SurfaceEngine::ObjectPath4D][i];
    return nullptr;
}

void MainWindow::loadObjectPathText()
{
    GLWidget *gl = ui->glWidget;
    const int selected = gl->selectedObject();
    // La bozza dell'oggetto, se ne ha una: il testo scritto non sparisce.
    const bool hasSession = selected > 0 && selected < int(m_objectSessions.size());
    const auto &draft = hasSession ? m_objectSessions[selected].pathDraft
                                   : std::optional<std::array<std::array<QString, 4>, 2>>();
    for (int kind = 0; kind < 2; ++kind) {
        const QStringList path = gl->objectPath(selected, kind);
        for (int i = 0; i < 4; ++i)
            m_objectPathText[kind][i] = selected <= 0 ? QString() : draft ? (*draft)[kind][i] : path.value(i);
    }
}

// Il testo di un campo del path della camera come lo compila
// compilePath*FromFields: vuoto = 0, la virgola e' il punto. Due testi uguali
// cosi' sono lo stesso path (al load il motore riceve i campi grezzi).
static QString cameraPathText(QString s)
{
    s = s.trimmed();
    return s.isEmpty() ? QStringLiteral("0") : s.replace(QLatin1Char(','), QLatin1Char('.'));
}

void MainWindow::noteObjectPathDraft()
{
    if (!m_uiReady) return;
    GLWidget *gl = ui->glWidget;
    const int k = gl ? gl->selectedObject() : 0;
    if (k <= 0 || k >= int(m_objectSessions.size())) return;
    std::array<std::array<QString, 4>, 2> draft;
    bool differs = false;
    for (int kind = 0; kind < 2; ++kind) {
        const QStringList applied = gl->objectPath(k, kind);
        for (int i = 0; i < 4; ++i) {
            draft[kind][i] = m_objectPathText[kind][i];
            if (m_objectPathText[kind][i].trimmed() != applied.value(i).trimmed()) differs = true;
        }
    }
    if (differs) m_objectSessions[k].pathDraft = draft;
    else m_objectSessions[k].pathDraft.reset();
    refreshPathFieldMarks();
}

void MainWindow::markNotApplied(QWidget *field, bool on, const QString &tip)
{
    if (!field) return;
    const bool was = isMarkedNotApplied(field);
    // Il tooltip di prima torna se nel frattempo nessuno l'ha riscritto
    // (refreshPathControls rimette ai campi dei path quello degli oggetti fissi).
    if (on && !was) field->setProperty("baseToolTip", field->toolTip());
    if (on) field->setToolTip(tip);
    else if (was && field->toolTip() == field->property("notAppliedTip").toString())
        field->setToolTip(field->property("baseToolTip").toString());
    field->setProperty("notAppliedTip", on ? tip : QString());
    if (on == was) return;
    field->setProperty("notApplied", on);
    // Una proprieta' dinamica cambiata non ricalcola il foglio di stile da sola.
    field->style()->unpolish(field);
    field->style()->polish(field);
    field->update();
}

void MainWindow::refreshPathFieldMarks()
{
    if (!m_uiReady) return;
    GLWidget *gl = ui->glWidget;
    if (!gl) return;
    QLineEdit *const fields3D[] = { ui->lineX_P3D, ui->lineY_P3D, ui->lineZ_P3D, ui->lineR_P3D };
    QLineEdit *const fields4D[] = { ui->lineX_P, ui->lineY_P, ui->lineZ_P, ui->lineP_P,
                                    ui->lineAlpha_P, ui->lineBeta_P, ui->lineGamma_P };
    const int selected = gl->selectedObject();
    if (selected > 0) {
        // L'oggetto: X, Y, Z (e P nel 4D) contro il suo path applicato; R e
        // gli angoli non sono suoi.
        const QString removeHint = QStringLiteral(" With all the fields empty, Enter removes the path.");
        const QString escHint = QStringLiteral(" Esc puts back the applied path.");
        for (int kind = 0; kind < 2; ++kind) {
            QLineEdit *const *fields = kind == SurfaceEngine::ObjectPath3D ? fields3D : fields4D;
            const int count = kind == SurfaceEngine::ObjectPath3D ? 4 : 7;
            const int own = kind == SurfaceEngine::ObjectPath3D ? 3 : 4;
            const QStringList applied = gl->objectPath(selected, kind);
            const QString tip = QStringLiteral("Not applied yet: ")
                                + (gl->isObjectPathRunning(selected, kind) ? QStringLiteral("press Enter to apply it.")
                                                                           : QStringLiteral("DEPARTURE or START applies it."))
                                + removeHint + escHint;
            for (int i = 0; i < count; ++i)
                markNotApplied(fields[i], i < own && m_objectPathText[kind][i].trimmed() != applied.value(i).trimmed(), tip);
        }
        return;
    }
    // La camera: conta solo il path su cui e' (in corsa o fermo, il cursore T
    // e il RESET lo usano); il testo e' confrontato come lo compila
    // compilePath*FromFields (cameraPathText).
    const auto norm = cameraPathText;
    const std::optional<CameraPaths::Path> on = cameraPath();
    const QString tip = QStringLiteral("Not applied yet: press Enter to apply it. Esc puts back the applied path.");
    SurfaceEngine *env = gl->environmentEngine();
    const QStringList applied3D = env ? env->appliedPath3D() : QStringList();
    const QStringList applied4D = env ? env->appliedPath4D() : QStringList();
    for (int i = 0; i < 4; ++i)
        markNotApplied(fields3D[i], on == CameraPaths::Path3D && norm(lineText(fields3D[i])) != norm(applied3D.value(i)), tip);
    for (int i = 0; i < 7; ++i)
        markNotApplied(fields4D[i], on == CameraPaths::Path4D && norm(lineText(fields4D[i])) != norm(applied4D.value(i)), tip);
}

void MainWindow::revertPathFieldsOnEscape(const QString &fieldName)
{
    GLWidget *gl = ui->glWidget;
    if (!gl) return;
    const bool is3D = fieldName.endsWith(QLatin1String("_P3D"));
    const int selected = gl->selectedObject();
    if (selected > 0) {
        const int kind = is3D ? SurfaceEngine::ObjectPath3D : SurfaceEngine::ObjectPath4D;
        const QStringList applied = gl->objectPath(selected, kind);
        for (int i = 0; i < 4; ++i) m_objectPathText[kind][i] = applied.value(i);
        showPathFields();
        noteObjectPathDraft();
        return;
    }
    // La camera: il testo del path che ha applicato, se la camera e' su di lui.
    const CameraPaths::Path p = is3D ? CameraPaths::Path3D : CameraPaths::Path4D;
    if (cameraPath() != p) return;
    SurfaceEngine *env = gl->environmentEngine();
    if (!env) return;
    const QStringList applied = is3D ? env->appliedPath3D() : env->appliedPath4D();
    QLineEdit *const fields3D[] = { ui->lineX_P3D, ui->lineY_P3D, ui->lineZ_P3D, ui->lineR_P3D };
    QLineEdit *const fields4D[] = { ui->lineX_P, ui->lineY_P, ui->lineZ_P, ui->lineP_P,
                                    ui->lineAlpha_P, ui->lineBeta_P, ui->lineGamma_P };
    QLineEdit *const *fields = is3D ? fields3D : fields4D;
    const int count = is3D ? 4 : 7;
    const auto table = lineFieldTable();
    for (int i = 0; i < count; ++i) {
        if (cameraPathText(lineText(fields[i])) == cameraPathText(applied.value(i))) continue;
        // Il path compilato da un campo vuoto dice "0": il campo torna vuoto.
        QString text = applied.value(i).trimmed();
        if (text == QLatin1String("0")) text.clear();
        for (const auto &f : table)
            if (f.first == fields[i] && f.second) setLineText(*f.second, text);
    }
    if (is3D) checkPath3DFields();
    else checkPathFields();
    refreshPathFieldMarks();
}

void MainWindow::showPathFields()
{
    const bool object = pathFieldsShowObject();
    for (const auto &f : lineFieldTable()) {
        QLineEdit *edit = f.first;
        if (!edit || !isPathEquationField(edit->objectName())) continue;
        const QString *slot = objectPathSlot(edit);
        const QString text = !object ? *f.second : slot ? *slot : QString();
        if (edit->text() == text) continue;
        const QSignalBlocker blocker(edit);
        edit->setText(text);
        edit->setCursorPosition(0);   // l'inizio di un'espressione lunga
    }
    GLWidget *gl = ui->glWidget;
    if (!gl) return;
    const int selected = gl->selectedObject();
    const QSignalBlocker block3D(ui->speed3DSlider), block4D(ui->speed4DSlider);
    ui->speed3DSlider->setValue(object ? gl->objectPathSpeed(selected, SurfaceEngine::ObjectPath3D)
                                       : m_scene.pathSpeed3D);
    ui->speed4DSlider->setValue(object ? gl->objectPathSpeed(selected, SurfaceEngine::ObjectPath4D)
                                       : m_scene.pathSpeed4D);
    refreshPathFieldMarks();
}

void MainWindow::setSelectedObjectPathSpeed(int kind, int speed)
{
    ui->glWidget->setObjectPathSpeed(ui->glWidget->selectedObject(), kind, speed);
    m_sceneObjectsChanged = true;
}

// INVIO su un campo del path: la regola dei path dell'ambiente, col path
// FERMO che aspetta il suo Departure (richiesta dell'utente, 2026-10-24: prima
// ogni Invio, e ogni uscita dal campo, applicava e avviava anche un path scritto
// a meta'). In corsa la modifica entra subito. Svuotati tutti i campi il path
// si toglie, in corsa o FERMO: a path fermo l'Invio non faceva nulla e
// Departure, coi campi vuoti, e' spento, quindi un path fermo non si toglieva
// in nessun modo. L'oggetto restava spostato dal path e il master lo faceva
// ripartire, riscrivendo i campi (segnalato dall'utente, 2026-11-25).
void MainWindow::applyObjectPathFromDock(int kind)
{
    GLWidget *gl = ui->glWidget;
    const int selected = gl->selectedObject();
    bool cleared = true;
    for (const QString &text : m_objectPathText[kind])
        if (!text.trimmed().isEmpty()) cleared = false;
    if (!gl->isObjectPathRunning(selected, kind) && !(cleared && gl->objectHasPath(selected, kind))) return;
    if (commitObjectPathFields(kind)) {
        updateMasterButtonState();
        refreshSceneTime();
    }
}

// Departure con un oggetto selezionato: applica i campi e avvia il path, dal
// tempo a cui era, al posto dell'altro tipo se era quello a correre; a path in
// corsa lo ferma. Vale anche a scena ferma dal master: e' il comando del solo
// path, come GO per le rotazioni.
void MainWindow::onObjectPathGoClicked(int kind)
{
    GLWidget *gl = ui->glWidget;
    const int selected = gl->selectedObject();
    if (selected <= 0) return;
    if (gl->isObjectPathRunning(selected, kind)) {
        gl->setObjectPathRunning(selected, false);
    } else {
        if (!commitObjectPathFields(kind)) return;
        gl->setObjectPathKind(selected, kind);
        gl->setObjectPathRunning(selected, true);
    }
    updateMasterButtonState();
    refreshSceneTime();
}

// Il path scritto nei dock, al selezionato. Senza la sostituzione virgola ->
// punto dei path della camera: romperebbe mod(a,b), atan2(y,x) e simili.
bool MainWindow::commitObjectPathFields(int kind)
{
    // Un secondo Invio mentre il popup d'errore e' aperto.
    if (m_refreshingObjects || m_applyingObjectPath) return false;
    GLWidget *gl = ui->glWidget;
    const int selected = gl->selectedObject();
    if (selected <= 0) return false;
    QString text[4];
    for (int i = 0; i < 4; ++i) text[i] = m_objectPathText[kind][i].trimmed();
    const QStringList current = gl->objectPath(selected, kind);
    if (text[0] == current.value(0) && text[1] == current.value(1) && text[2] == current.value(2)
        && text[3] == current.value(3)) {
        noteObjectPathDraft();   // il testo e' quello applicato: niente bozza
        return true;
    }
    m_applyingObjectPath = true;
    bool ok = true;
    for (int i = 0; i < 4 && ok; ++i)
        ok = InputValidator::validateExpressionSyntax(this, text[i], QLatin1String("XYZP").mid(i, 1) + "(t)");
    if (ok && !gl->setObjectPath(selected, kind, text[0], text[1], text[2], text[3])) {
        ok = false;
        QMessageBox::warning(this, QStringLiteral("Error"),
                             QStringLiteral("Object path compilation error.\nCheck the syntax: "
                                            "t and the constants A-F and s."));
    }
    m_applyingObjectPath = false;
    if (!ok) return false;   // il testo resta, per correggerlo; il path e' quello di prima
    m_sceneObjectsChanged = true;
    noteObjectPathDraft();   // applicato: la bozza (dell'altro tipo, se c'e') e i segni
    refreshPathControls();
    return true;
}

// Prima dello START: dopo, forEachOtherObject riseleziona gli oggetti e
// loadObjectPathText rimette nei campi i path applicati, e il testo scritto
// andava perso (i campi svuotati si riempivano di nuovo e il path ripartiva).
bool MainWindow::commitSelectedObjectPathDrafts()
{
    if (!pathFieldsShowObject()) return true;
    for (int kind = 0; kind < 2; ++kind)
        if (!commitObjectPathFields(kind)) return false;
    return true;
}

void MainWindow::refreshPathControls()
{
    if (!m_paths || !ui->glWidget) return;
    GLWidget *gl = ui->glWidget;
    const int selected = gl->selectedObject();
    const QString departure = QStringLiteral("DEPARTURE"), stop = QStringLiteral("STOP");
    ui->lineR_P3D->setEnabled(selected == 0);
    // Un oggetto FISSO non ha moti propri: campi e Departure dei suoi path
    // spenti. I campi del path 3D non hanno altre regole: prima del ritorno
    // dell'ambiente, perche' si riaccendano anche passando a lui.
    const bool fixed = gl->objectFixed(selected);
    for (QLineEdit *field : { ui->lineX_P3D, ui->lineY_P3D, ui->lineZ_P3D, ui->lineX_P, ui->lineY_P, ui->lineZ_P,
                              ui->lineP_P }) {
        field->setToolTip(fixed ? QStringLiteral("A fixed object has no path of its own. The camera path is written "
                                                 "with the Environment selected.")
                                : QString());
    }
    for (QLineEdit *field : { ui->lineX_P3D, ui->lineY_P3D, ui->lineZ_P3D })
        field->setEnabled(!fixed);
    if (selected == 0) {
        ui->btnDeparture->setText(pathRunning(CameraPaths::Path4D) ? stop : departure);
        ui->btnDeparture3D->setText(pathRunning(CameraPaths::Path3D) ? stop : departure);
        refreshPathFieldMarks();   // dopo i tooltip qui sopra: il segno li copre
        return;
    }
    const bool running3D = gl->isObjectPathRunning(selected, SurfaceEngine::ObjectPath3D);
    const bool running4D = gl->isObjectPathRunning(selected, SurfaceEngine::ObjectPath4D);
    const auto written = [this](int kind) {
        for (const QString &text : m_objectPathText[kind])
            if (!text.trimmed().isEmpty()) return true;
        return false;
    };
    const bool written4D = written(SurfaceEngine::ObjectPath4D);
    ui->btnDeparture3D->setText(running3D ? stop : departure);
    ui->btnDeparture->setText(running4D ? stop : departure);
    // Departure avvia cio' che e' scritto: senza campi non c'e' niente da avviare.
    ui->btnDeparture3D->setEnabled(!fixed && (running3D || written(SurfaceEngine::ObjectPath3D)));
    ui->btnDeparture->setEnabled(!fixed && (running4D || written4D));
    // Il path 4D solo nelle scene 4D e sugli oggetti parametrici: e' la P a
    // distinguerlo dal 3D, e il ray marching non passa dalla proiezione 4D. Uno
    // gia' scritto resta modificabile, per poterlo togliere se l'ambiente non e'
    // piu' 4D.
    const bool usable4D = (sceneIs4D() && !implicitMode()) || written4D;
    for (QLineEdit *field : { ui->lineX_P, ui->lineY_P, ui->lineZ_P, ui->lineP_P })
        field->setEnabled(usable4D && !fixed);
    refreshPathFieldMarks();
}

bool MainWindow::sceneTimeCanRun() const
{
    return hasPath4DInput() || hasPath3DInput()
           || (ui->glWidget && ui->glWidget->objectHasRotationSpeed(0)) || driveOwnsCamera();
}

void MainWindow::refreshSceneSlot()
{
    if (!m_btnScene || !m_btnObjectSelector) return;
    const bool started = sceneStarted();
    m_btnScene->setVisible(!started);
    m_btnSceneSpace->setVisible(started);
    if (started) {
        const SceneSpace space = shownSceneSpace();
        m_btnSceneSpace->setText(space == SceneSpace::SpaceH3   ? QStringLiteral("H³")
                                 : space == SceneSpace::SpaceS3 ? QStringLiteral("S³")
                                 : space == SceneSpace::Space4D ? QStringLiteral("4D")
                                                                : QStringLiteral("R³"));
    }
    m_btnObjectSelector->setVisible(started);
}

// LO SPAZIO DELLA SCENA e il cursore T nella barra di stato: aggiornati 5
// volte al secondo, sempre, dal timer m_sceneTimeTimer (setupStatusBar), e
// subito dove lo stato cambia (path e rotazioni partono e si fermano da tanti
// punti).
void MainWindow::refreshSceneTime()
{
    if (!ui->glWidget) return;
    refreshSceneSlot();
    refreshSceneTimeSlider();
}

void MainWindow::selectSceneObjectFromUi(int index)
{
    if (driveRefusesSelection(index)) { refreshObjectsUi(); return; }
    selectSceneObject(index);
    refreshObjectsUi();
    // Nessun messaggio (decisione dell'utente, 2026-11-13): quello di un
    // oggetto compare quando entra (addShapeToScene), quello della scena quando
    // la si apre (loadSceneFile); cambiare selezione non lo ripete.
}

void MainWindow::showObjectSelectorMenu()
{
    QMenu menu(this);
    GLWidget *gl = ui->glWidget;
    for (int k = 0; k < gl->objectCount(); ++k) {
        QAction *a = menu.addAction(m_objectList ? m_objectList->item(k)->text() : QString::number(k));
        a->setCheckable(true);
        a->setChecked(k == gl->selectedObject());
        connect(a, &QAction::triggered, this, [this, k]() { selectSceneObjectFromUi(k); });
    }
    menu.exec(m_btnObjectSelector->mapToGlobal(QPoint(0, 0)) - QPoint(0, menu.sizeHint().height()));
}

void MainWindow::duplicateSceneObject(int index)
{
    if (refusedWhileRecording()) return;   // durante il REC la scena non cambia
    GLWidget *gl = ui->glWidget;
    if (index <= 0 || index >= gl->objectCount()) return;
    selectSceneObject(index);
    const ObjectSession source = m_objectSessions[index];
    const float sectionP = gl->objectSectionP();
    // LA SUA SHAPE COM'E' ORA (lo stesso buildSurfaceJson del Save Shape: le
    // equazioni, le costanti e i colori modificati restano), aperta come dal
    // ramo Shapes: niente texture, moti, path, finestra e posizione della
    // sorgente, e la scala con cui la sorgente e' entrata, non quella data dopo
    // (decisione dell'utente, 2026-10-24: prima la copia era il record intero,
    // con tutti i suoi parametri). Il messaggio e' nella Shape.
    LibraryManager lm;
    const LibraryItem copy = lm.parseJsonObject(m_presetSerializer->buildSurfaceJson(source.name),
                                                LibraryType::Surface, QString());
    // Il contatore della sorgente si toglie prima di contare: la copia di
    // "Mobius 2 (2)" e' "Mobius 2 (3)", non "Mobius 2 (2) (2)". La copia nuova
    // diventa il selezionato, quindi Duplicate ripetuto copia sempre una copia.
    static const QRegularExpression counter(QStringLiteral(" \\(\\d+\\)$"));
    QString stem = source.name;
    stem.remove(counter);
    const int added = addShapeObject(copy, uniqueObjectName(stem), source.openingScale);
    gl->setObjectSectionP(sectionP);   // quella scritta nella Shape ha dentro anche la quota della scena
    // La copia viene dalla stessa voce della Library.
    m_objectSessions[added].libraryPath = source.libraryPath;
    refreshSphericalNativeObjects();
    focusLibraryPath(source.libraryPath);
    // La Shape scrive l'orientamento di ADESSO, dove il GO ha portato la
    // sorgente: la copia parte da quello d'apertura (la posa del RESET).
    gl->resetOrientation(source.startOrientation);
    captureObjectStartPose();
}

QString MainWindow::emptyObjectRefusal(EmptyObjectKind kind) const
{
    const SceneSpace space = shownSceneSpace();
    const bool rayMarching = kind == EmptyObjectKind::RayMarching || kind == EmptyObjectKind::CrossSection;
    if (space == SceneSpace::Space4D && rayMarching)
        return QStringLiteral("A 4D scene takes no ray marching, cross sections included.");
    if (space == SceneSpace::SpaceH3 && kind == EmptyObjectKind::CrossSection)
        return QStringLiteral("A slice of a 4D shape has no meaning in hyperbolic space.");
    return QString();
}

void MainWindow::showAddObjectMenu()
{
    if (!m_btnObjectAdd || !sceneStarted()) return;
    if (refusedWhileRecording()) return;   // durante il REC la scena non cambia
    QMenu menu(this);
    menu.setToolTipsVisible(true);
    const auto add = [&](const QString &text, EmptyObjectKind kind) {
        QAction *action = menu.addAction(text);
        const QString why = emptyObjectRefusal(kind);
        action->setEnabled(why.isEmpty());
        if (!why.isEmpty()) action->setToolTip(why);
        connect(action, &QAction::triggered, this, [this, kind]() { addEmptyObject(kind); });
    };
    add(QStringLiteral("Surface"), EmptyObjectKind::Surface);
    add(QStringLiteral("Tube"), EmptyObjectKind::Tube);
    add(QStringLiteral("Ray Marching"), EmptyObjectKind::RayMarching);
    add(QStringLiteral("Cross Section"), EmptyObjectKind::CrossSection);
    menu.exec(m_btnObjectAdd->mapToGlobal(QPoint(0, m_btnObjectAdd->height())));
}

int MainWindow::addEmptyObject(EmptyObjectKind kind)
{
    GLWidget *gl = ui->glWidget;
    if (!gl || !sceneStarted() || !emptyObjectRefusal(kind).isEmpty()) return -1;
    const bool rayMarching = kind == EmptyObjectKind::RayMarching || kind == EmptyObjectKind::CrossSection;
    // I valori di partenza di NEW nel suo modo: dominio, nessun taglio, A..F a
    // 1, la S e i passi del modo, Shell in ray marching. Da defaultScene, la
    // sede unica: qui se ne leggono solo i campi che non dipendono dalla scena
    // a schermo.
    const SceneState def = defaultScene(rayMarching ? 1 : 0, /*loadDefaultSurface=*/false, false);
    LibraryItem d;
    d.type = LibraryType::Motion;   // il load dei record riconosce chi non ha superficie
    d.name = kind == EmptyObjectKind::Surface     ? QStringLiteral("Surface")
             : kind == EmptyObjectKind::Tube      ? QStringLiteral("Tube")
             : kind == EmptyObjectKind::RayMarching ? QStringLiteral("Ray Marching")
                                                    : QStringLiteral("Cross Section");
    d.isImplicitMode = rayMarching;
    d.usesCrossSection = kind == EmptyObjectKind::CrossSection;
    d.hybridMarcher = d.usesCrossSection;   // il default del parser per i record senza la chiave
    d.isTube = kind == EmptyObjectKind::Tube;
    d.tubeThickness = def.tube.thickness;
    if (!rayMarching) {
        d.uMinExpr = def.lim.uMin;  d.uMaxExpr = def.lim.uMax;
        d.vMinExpr = def.lim.vMin;  d.vMaxExpr = def.lim.vMax;
        d.wMinExpr = def.lim.wMin;  d.wMaxExpr = def.lim.wMax;
        d.uMin = def.lim.uMin.toFloat();  d.uMax = def.lim.uMax.toFloat();
        d.vMin = def.lim.vMin.toFloat();  d.vMax = def.lim.vMax.toFloat();
        d.wMin = def.lim.wMin.toFloat();  d.wMax = def.lim.wMax.toFloat();
    }
    // Nessun taglio x/y/z: +-1000 e' il "campo vuoto" di limitTextsFromItem.
    d.xMin = d.yMin = d.zMin = -1000.0f;
    d.xMax = d.yMax = d.zMax = 1000.0f;
    d.a = def.constants.a.toFloat();  d.b = def.constants.b.toFloat();  d.c = def.constants.c.toFloat();
    d.d = def.constants.d.toFloat();  d.e = def.constants.e.toFloat();  d.f = def.constants.f.toFloat();
    d.s = def.constants.s.toFloat();
    d.steps = def.steps;
    d.renderMode = rayMarching && def.implicitShell ? 10 : 0;   // la decina = Shell (choicesFromItem)
    // Il verde di NEW (resetAppearanceForNewScene). Senza colore il load del
    // record (applyRecordColors) lasciava all'oggetto parametrico il bianco
    // dell'oggetto appena creato, mentre il ramo del ray marching passava dal
    // verde: Surface e Tube uscivano grigi, Ray Marching e Cross Section verdi.
    d.hasCustomColors = true;
    d.surfaceColor = QColor::fromRgbF(0.20f, 0.80f, 0.20f);
    d.color1 = d.surfaceColor.name();
    const int index = addShapeObject(d, uniqueObjectName(d.name), 1.0f);
    // Non viene dalla Library: nessuna voce da evidenziare.
    m_objectSessions[index].libraryPath.clear();
    return index;
}

QJsonObject MainWindow::objectMotionJson() const
{
    const GLWidget *gl = ui->glWidget;
    QJsonObject speeds;
    speeds["nutation"] = double(gl->getNutationSpeed());
    speeds["precession"] = double(gl->getPrecessionSpeed());
    speeds["spin"] = double(gl->getSpinSpeed());
    speeds["omega"] = double(gl->getOmegaSpeed());
    speeds["phi"] = double(gl->getPhiSpeed());
    speeds["psi"] = double(gl->getPsiSpeed());
    QJsonObject motion;
    motion["speeds"] = speeds;
    // Il GO, anche a tick fermo: un Save dal menu della Library avviene coi
    // moti tenuti fermi (GLWidget::holdObjectMotion).
    motion["rotating"] = gl->isGoOn();
    return motion;
}

void MainWindow::applyObjectMotion(const QJsonObject &motion)
{
    GLWidget *gl = ui->glWidget;
    const QJsonObject s = motion.value(QStringLiteral("speeds")).toObject();
    gl->setNutationSpeed(float(s.value(QStringLiteral("nutation")).toDouble()));
    gl->setPrecessionSpeed(float(s.value(QStringLiteral("precession")).toDouble()));
    gl->setSpinSpeed(float(s.value(QStringLiteral("spin")).toDouble()));
    gl->setOmegaSpeed(float(s.value(QStringLiteral("omega")).toDouble()));
    gl->setPhiSpeed(float(s.value(QStringLiteral("phi")).toDouble()));
    gl->setPsiSpeed(float(s.value(QStringLiteral("psi")).toDouble()));
    // Il GO solo con qualcosa da far girare, come il tasto (onStopClicked).
    const bool rotating = motion.value(QStringLiteral("rotating")).toBool() && hasAnyRotationSpeed();
    if (rotating) gl->resumeMotion();
    else gl->pauseMotion();
    refreshRotationSpeedLabels();
    if (ui->btnStart_2) ui->btnStart_2->setText(gl->isAnimating() ? "STOP" : "GO");
}

QString MainWindow::composedObjectsHint() const
{
    // Il messaggio dell'oggetto selezionato e' in m_currentHintText: la sua
    // sessione si aggiorna solo quando lo si lascia.
    // Ogni messaggio UNA volta: due oggetti uguali (o un oggetto uguale
    // all'ambiente) hanno lo stesso testo, e ripeterlo non dice niente di piu'.
    // Davanti al testo i nomi di tutti gli oggetti che lo condividono.
    const int selected = ui->glWidget->selectedObject();
    QString envText;
    QStringList texts;                 // nell'ordine degli oggetti
    QHash<QString, QStringList> names; // testo -> oggetti che lo hanno
    for (int k = 0; k < int(m_objectSessions.size()); ++k) {
        const QString text = (k == selected ? m_currentHintText : m_objectSessions[k].hintText).trimmed();
        if (text.isEmpty()) continue;
        if (k == 0) { envText = text; continue; }
        if (text == envText) continue;   // lo dice gia' l'ambiente
        if (!names.contains(text)) texts << text;
        names[text] << m_objectSessions[k].name;
    }
    QStringList parts;
    if (!envText.isEmpty()) parts << envText;
    for (const QString &text : texts)
        parts << names.value(text).join(QStringLiteral(", ")) + QStringLiteral(": ") + text;
    return parts.join(QStringLiteral("\n\n"));
}

// Il messaggio composto si mostra e basta: showSceneHint lo scriverebbe in
// m_currentHintText, e al primo Save diventerebbe il messaggio dell'ambiente.
void MainWindow::showComposedObjectsHint()
{
    const QString text = composedObjectsHint();
    if (text.isEmpty() || !ui->glWidget) return;
    if (!m_hintOverlay) m_hintOverlay = new SceneHintOverlay(ui->glWidget, this);
    const float seconds = ui->glWidget->selectedObject() == 0 ? m_currentHintSeconds
                                                               : m_objectSessions[0].hintSeconds;
    m_hintOverlay->show(text, seconds);
}
