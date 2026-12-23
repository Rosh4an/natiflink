//@ pragma AppId natiflink-ui
//@ pragma ShellId natiflink-ui
//@ pragma Env QT_WAYLAND_DISABLE_WINDOWDECORATION=1
import QtQuick
import QtQuick.Shapes
import Quickshell
import Quickshell.Io

// Lanceur de natiflink : montre l'etat de l'hote, reprend le jeu en cours ou ouvre Big Picture.
ShellRoot {
    id: app

    // Francais si la langue du systeme l'est, anglais sinon.
    readonly property bool fr: (Quickshell.env("LC_ALL") || Quickshell.env("LC_MESSAGES") || Quickshell.env("LANG") || "").startsWith("fr")
    function t(anglais, francais) { return fr ? francais : anglais }

    readonly property string dossier: Quickshell.shellDir
    readonly property string client: Quickshell.env("NATIFLINK_BIN") || dossier + "/../../bin/natiflink"
    readonly property string sonde: Quickshell.env("NATIFLINK_ETAT") || dossier + "/etat.py"

    property bool enJeu: flux.running
    property bool reglagesLus: false
    property var etat: ({ ligne: false, ms: null, steam: false, nom: null, jeu: null, sur: false })
    property bool vu: false       // premiere reponse recue
    property bool patience: true  // laisse le temps de reconnaitre un jeu avant de proposer Big Picture
    property string message: ""
    property bool clavier: false

    readonly property string nom: etat.nom || reglages.nom || reglages.hote
    readonly property bool vide: reglagesLus && reglages.hote === ""  // aucune machine choisie
    readonly property bool cherche: vide ? trouve.running : !vu || (etat.ligne && !etat.sur && patience)
    readonly property bool pret: !vide && !cherche && etat.ligne && etat.steam

    function lancer(bureau) {
        if (flux.running || !pret) return
        message = ""
        flux.derniere = ""
        let args = [client, "--host", reglages.hote, "--fullscreen", "on", "--desktop", bureau ? "on" : "off",
                    "--stats", reglages.mesures ? "on" : "off"]
        if (reglages.image === "detail") args = args.concat(["--size", "2560x1440", "--bitrate", "50000"])
        flux.command = args
        flux.running = true
    }
    function accents(t) { // les messages du client sont en ASCII
        const m = { refuse: "refusé", hote: "hôte", reponse: "réponse", occupe: "occupé", delai: "délai", depasse: "dépassé", annule: "annulé" }
        return t.replace(/[a-z]+/g, x => m[x] || x)
    }
    function changerHote(h) {
        if (h === reglages.hote) return
        surveille.running = false
        reglages.nom = ""
        reglages.hote = h
        relancerSonde()
        surveille.running = Qt.binding(() => app.reglagesLus && !app.enJeu && !app.vide)
    }
    function relancerSonde() {
        vu = false
        patience = true
        attente.restart()
        etat = { ligne: false, ms: null, steam: false, nom: null, jeu: null, sur: false }
    }

    // Couleurs du bureau (Nilastia), avec une palette de secours.
    readonly property var c: {
        const base = { surface: "0f0d12", surfaceContainerLow: "141218", surfaceContainer: "1b181f", surfaceContainerHigh: "211e26", surfaceContainerHighest: "27242d",
            onSurface: "eae3ef", onSurfaceVariant: "afa9b4", outline: "78737e", outlineVariant: "4a4650", primary: "cec0ec",
            onPrimary: "453a5f", primaryContainer: "574c72", onPrimaryContainer: "eadeff", secondary: "ccc2db", onSecondary: "433d51",
            secondaryContainer: "3e384c", onSecondaryContainer: "c4bbd4", errorContainer: "871c34", onErrorContainer: "ff97a3" }
        const lu = theme.colours || {}
        const r = {}
        for (const k in base) r[k] = "#" + (lu[k] || base[k])
        return r
    }
    FileView {
        path: Quickshell.env("HOME") + "/.local/state/nilastia/scheme.json"
        watchChanges: true
        printErrors: false
        onFileChanged: reload()
        JsonAdapter { id: theme; property var colours: ({}) }
    }
    FileView {
        path: Quickshell.env("HOME") + "/.config/natiflink/ui.json"
        printErrors: false
        onLoaded: app.reglagesLus = true
        onLoadFailed: app.reglagesLus = true
        onAdapterUpdated: if (app.reglagesLus) writeAdapter()
        JsonAdapter {
            id: reglages
            property string hote: ""
            property string nom: ""      // nom affiche, appris de l'hote
            property string image: "reactif"
            property string reveil: ""   // commande facultative qui allume l'hote
            property bool mesures: false
        }
    }

    Timer { id: attente; interval: 7000; running: true; onTriggered: app.patience = false }
    Process {
        id: surveille
        command: ["python3", app.sonde, reglages.hote]
        running: app.reglagesLus && !app.enJeu && !app.vide
        stdout: SplitParser {
            onRead: ligne => {
                try { app.etat = JSON.parse(ligne) } catch (e) { return }
                app.vu = true
                if (app.etat.nom && app.etat.nom !== reglages.nom) reglages.nom = app.etat.nom
                if (app.etat.ms !== null) impulsion.restart()
            }
        }
    }
    Process {
        id: flux
        property string derniere: ""
        stderr: SplitParser { onRead: ligne => { if (ligne.trim() && !ligne.startsWith("[")) flux.derniere = ligne.trim() } }
        onExited: code => {
            app.message = code === 0 ? "" : app.accents(flux.derniere) || app.t("natiflink stopped (code " + code + ").", "natiflink s'est arrêté (code " + code + ").")
            app.relancerSonde()
        }
    }
    Process {
        id: allume
        command: ["sh", "-c", reglages.reveil]
        onExited: code => { if (code !== 0) app.message = app.t(app.nom + " did not turn on. You may have to do it in person.", app.nom + " ne s'est pas allumé. Il faut peut-être l'allumer sur place.") }
    }
    // Premier lancement : prend la premiere machine du reseau local ou Steam repond.
    Process {
        id: trouve
        command: [app.client, "list"]
        running: app.vide && !app.enJeu
        stdout: SplitParser {
            onRead: ligne => {
                const m = ligne.match(/^(.+)  ([0-9a-fA-F.:]+):[0-9]+  /)
                if (m && app.vide) { app.changerHote(m[2]); reglages.nom = m[1] }
            }
        }
    }

    FloatingWindow {
        id: fenetre
        title: "natiflink"
        visible: !app.enJeu
        // Taille fixe : niri l'ouvre alors en fenetre flottante.
        minimumSize: Qt.size(640, 544)
        maximumSize: Qt.size(640, 544)
        color: app.c.surface
        onClosed: Qt.quit()

        // Echelle typographique Material 3.
        component Titre: Text {
            font { family: "Google Sans Flex"; pixelSize: 28; weight: 500 }
            color: app.c.onSurface
        }
        component Corps: Text {
            font { family: "Google Sans Flex"; pixelSize: 14 }
            color: app.c.onSurfaceVariant
        }
        component Symbole: Text {
            renderType: Text.NativeRendering
            font { family: "Material Symbols Rounded"; pixelSize: 24 }
            color: app.c.onSurfaceVariant
        }

        FocusScope {
            anchors.fill: parent
            focus: true
            Keys.onEscapePressed: Qt.quit()
            Keys.onTabPressed: e => { app.clavier = true; e.accepted = false }
            Keys.onBacktabPressed: e => { app.clavier = true; e.accepted = false }

            // Barre d'application.
            Text {
                x: 28; height: 56
                verticalAlignment: Text.AlignVCenter
                text: "natiflink"
                font { family: "Google Sans Flex"; pixelSize: 20; weight: 500 }
                color: app.c.onSurface
            }
            Symbole {
                anchors { right: parent.right; rightMargin: 16; top: parent.top; topMargin: 8 }
                width: 40; height: 40
                horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                text: "close"
                Accessible.role: Accessible.Button
                Accessible.name: app.t("Close", "Fermer")
                Rectangle { anchors.fill: parent; radius: 20; color: app.c.onSurfaceVariant; opacity: fermer.pressed ? 0.1 : fermer.containsMouse ? 0.08 : 0 }
                MouseArea { id: fermer; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: Qt.quit() }
            }

            // Carte d'etat : le cable est tendu si l'hote repond, il pend sinon.
            Rectangle {
                id: carte
                x: 20; y: 56
                width: parent.width - 40; height: 232
                radius: 28
                color: app.message ? app.c.errorContainer : app.pret ? app.c.primaryContainer : app.c.surfaceContainer
                readonly property color encre: app.message ? app.c.onErrorContainer : app.pret ? app.c.onPrimaryContainer : app.c.onSurface
                Behavior on color { ColorAnimation { duration: 300 } }

                Item {
                    id: lien
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 24 }
                    height: 112
                    property real pend: app.etat.ligne ? 16 : 118
                    Behavior on pend { NumberAnimation { duration: 700; easing.type: Easing.OutBack } }
                    readonly property real x1: 84
                    readonly property real x2: width - 84
                    readonly property real y0: 30
                    function px(t) { return x1 + (x2 - x1) * t }
                    function py(t) { return y0 + 2 * t * (1 - t) * pend }

                    Shape {
                        anchors.fill: parent
                        preferredRendererType: Shape.CurveRenderer
                        ShapePath {
                            strokeColor: app.etat.ligne ? carte.encre : app.c.outline
                            strokeWidth: 4
                            fillColor: "transparent"
                            capStyle: ShapePath.RoundCap
                            startX: lien.x1; startY: lien.y0
                            PathQuad { x: lien.x2; y: lien.y0; controlX: lien.width / 2; controlY: lien.y0 + lien.pend }
                        }
                    }
                    // Un aller-retour a chaque reponse reelle de l'hote.
                    Rectangle {
                        id: point
                        property real t: 0
                        width: 16; height: 16; radius: 8
                        x: lien.px(t) - 8; y: lien.py(t) - 8
                        color: app.c.primary
                        border { width: 3; color: carte.color }
                        opacity: impulsion.running ? 1 : 0
                        SequentialAnimation {
                            id: impulsion
                            NumberAnimation { target: point; property: "t"; from: 0; to: 1; duration: 520; easing.type: Easing.InOutQuad }
                            NumberAnimation { target: point; property: "t"; from: 1; to: 0; duration: 520; easing.type: Easing.InOutQuad }
                        }
                    }
                    Text {
                        anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: 54 }
                        visible: app.etat.ligne && app.etat.ms !== null
                        text: app.etat.ms !== null ? Math.round(app.etat.ms) + " ms" : ""
                        font { family: "Google Sans Flex"; pixelSize: 16; weight: 500 }
                        color: carte.encre
                    }
                    Repeater {
                        model: [{ i: "laptop_windows", a: 0 }, { i: "desktop_windows", a: 1 }]
                        Symbole {
                            required property var modelData
                            x: modelData.a ? lien.width - width : 0
                            width: 72
                            horizontalAlignment: Text.AlignHCenter
                            text: modelData.i
                            font.pixelSize: 56
                            color: modelData.a && !app.etat.ligne ? app.c.outline : carte.encre
                        }
                    }
                    Corps {
                        y: 72; width: 72
                        horizontalAlignment: Text.AlignHCenter
                        text: app.t("This PC", "Portable")
                        color: carte.encre
                    }
                    // Nom de l'hote, modifiable sur place.
                    Rectangle {
                        width: Math.max(72, saisie.implicitWidth + 24); height: 32; radius: 8
                        x: Math.min(lien.width - 36 - width / 2, lien.width - width); y: 65
                        color: saisie.activeFocus ? app.c.surfaceContainerHighest : Qt.alpha(carte.encre, survol.hovered ? 0.08 : 0)
                        border { width: saisie.activeFocus ? 2 : 0; color: app.c.primary }
                        HoverHandler { id: survol; cursorShape: Qt.IBeamCursor }
                        TextInput {
                            id: saisie
                            anchors.centerIn: parent
                            text: activeFocus ? reglages.hote : app.nom || "PC"
                            activeFocusOnTab: true
                            maximumLength: 40
                            validator: RegularExpressionValidator { regularExpression: /[A-Za-z0-9][A-Za-z0-9._:-]*/ }
                            font { family: "Google Sans Flex"; pixelSize: 14 }
                            color: activeFocus ? app.c.onSurface : carte.encre
                            selectionColor: app.c.primary; selectedTextColor: app.c.onPrimary
                            Accessible.name: app.t("Address of the computer to join", "Adresse de la machine à rejoindre")
                            onActiveFocusChanged: if (activeFocus) selectAll()
                            onAccepted: { const h = text; jouer.forceActiveFocus(); app.changerHote(h) }
                            Keys.onEscapePressed: jouer.forceActiveFocus()
                        }
                    }
                }
                Column {
                    anchors { left: parent.left; right: parent.right; top: lien.bottom; leftMargin: 24; rightMargin: 24; topMargin: 6 }
                    spacing: 2
                    Titre {
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        height: 36
                        verticalAlignment: Text.AlignVCenter
                        fontSizeMode: Text.HorizontalFit
                        minimumPixelSize: 18
                        elide: Text.ElideRight
                        color: carte.encre
                        text: allume.running ? app.t("Turning on " + app.nom + "…", "Allumage de " + app.nom + "…")
                            : app.message ? app.t("Connection lost", "Connexion interrompue")
                            : app.vide ? (app.cherche ? app.t("Searching the network…", "Recherche sur le réseau…") : app.t("No computer found", "Aucune machine trouvée"))
                            : app.cherche ? app.t("Looking for " + app.nom + "…", "Recherche de " + app.nom + "…")
                            : !app.etat.ligne ? app.t(app.nom + " is not responding", app.nom + " ne répond pas")
                            : !app.etat.steam ? app.t("Steam is closed on " + app.nom, "Steam est fermé sur " + app.nom)
                            : app.etat.jeu ? app.t(app.etat.jeu + " is running", app.etat.jeu + " est déjà lancé")
                            : app.t(app.nom + " is ready", app.nom + " est prêt")
                    }
                    Corps {
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                        color: carte.encre
                        text: allume.running ? app.t("This can take up to 3 minutes.", "Ça peut prendre jusqu'à 3 minutes.")
                            : app.message ? app.message
                            : app.vide ? (app.cherche ? "" : app.t("Open Steam on your PC, or enter its name or address.", "Ouvre Steam sur ton PC, ou saisis son nom ou son adresse."))
                            : app.cherche ? ""
                            : !app.etat.ligne ? app.t("Check that it is on and connected to the network or VPN.", "Vérifie qu'il est allumé et connecté au réseau ou au VPN.")
                            : !app.etat.steam ? app.t("Open Steam on it. This window will notice.", "Ouvre Steam dessus, cette fenêtre le verra toute seule.")
                            : app.etat.jeu ? app.t("Go straight back to your game, without Big Picture.", "Tu reviens dans ta partie sans passer par Big Picture.")
                            : app.t("No game is running.", "Aucun jeu n'est lancé.")
                    }
                }
            }

            Item {
                id: actions
                anchors { left: carte.left; right: carte.right; top: carte.bottom; topMargin: 16 }
                height: 64
                Bouton {
                    id: jouer
                    readonly property bool eveil: !app.vide && !app.cherche && !app.etat.ligne && reglages.reveil !== ""
                    c: app.c
                    clavier: app.clavier
                    focus: true
                    width: parent.width - autre.width - 8
                    height: 64
                    enabled: app.vide ? !app.cherche : eveil ? !allume.running : app.pret
                    icone: app.vide ? "add" : eveil ? "power_settings_new" : "play_arrow"
                    texte: app.vide ? app.t("Choose a computer", "Choisir une machine") : eveil ? app.t("Turn on " + app.nom, "Allumer " + app.nom) : app.etat.jeu ? app.t("Resume " + app.etat.jeu, "Reprendre " + app.etat.jeu) : app.t("Open Big Picture", "Ouvrir Big Picture")
                    onChoisi: {
                        if (!enabled) return
                        if (app.vide) saisie.forceActiveFocus()
                        else if (eveil) { app.message = ""; allume.running = true }
                        else app.lancer(!!app.etat.jeu)
                    }
                }
                Bouton {
                    id: autre
                    anchors.right: parent.right
                    c: app.c
                    clavier: app.clavier
                    genre: "tonal"
                    height: 64
                    enabled: app.pret
                    texte: app.etat.jeu ? "Big Picture" : app.t("Desktop", "Bureau")
                    onChoisi: app.lancer(!app.etat.jeu)
                }
            }

            Corps {
                id: etiquette
                anchors { left: carte.left; leftMargin: 8; top: actions.bottom; topMargin: 20 }
                text: app.t("Picture quality", "Qualité d'image")
                font.weight: 500
                color: app.c.onSurface
            }
            Corps {
                anchors { right: carte.right; rightMargin: 8; baseline: etiquette.baseline }
                text: reglages.image === "detail" ? app.t("1440p, needs a good connection", "1440p, demande une bonne connexion") : app.t("1080p, shortest delay", "1080p, le délai le plus court")
            }
            Row {
                id: qualite
                anchors { left: carte.left; right: carte.right; top: etiquette.bottom; topMargin: 8 }
                spacing: 2
                Bouton {
                    c: app.c
                    clavier: app.clavier
                    genre: "segment"
                    premier: true
                    width: (parent.width - 2) / 2
                    actif: reglages.image !== "detail"
                    icone: actif ? "check" : "bolt"
                    texte: app.t("Responsive", "Réactive")
                    onChoisi: reglages.image = "reactif"
                }
                Bouton {
                    c: app.c
                    clavier: app.clavier
                    genre: "segment"
                    dernier: true
                    width: (parent.width - 2) / 2
                    actif: reglages.image === "detail"
                    icone: actif ? "check" : "hd"
                    texte: app.t("Detailed", "Détaillée")
                    onChoisi: reglages.image = "detail"
                }
            }

            // Element de liste avec interrupteur.
            Item {
                id: mesures
                anchors { left: carte.left; right: carte.right; top: qualite.bottom; topMargin: 12 }
                height: 56
                activeFocusOnTab: true
                Accessible.role: Accessible.CheckBox
                Accessible.name: app.t("Show statistics while playing", "Afficher les mesures pendant le jeu")
                Accessible.checked: reglages.mesures
                Keys.onSpacePressed: reglages.mesures = !reglages.mesures
                Keys.onReturnPressed: reglages.mesures = !reglages.mesures
                Rectangle {
                    anchors.fill: parent
                    radius: 16
                    color: Qt.alpha(app.c.onSurface, bascule.pressed ? 0.1 : bascule.containsMouse ? 0.08 : 0)
                    border { width: mesures.activeFocus && app.clavier ? 3 : 0; color: app.c.secondary }
                }
                Symbole { x: 8; anchors.verticalCenter: parent.verticalCenter; text: "monitoring" }
                Corps {
                    x: 48
                    anchors.verticalCenter: parent.verticalCenter
                    text: app.t("Show statistics while playing", "Afficher les mesures pendant le jeu")
                    font.pixelSize: 16
                    color: app.c.onSurface
                }
                Rectangle {
                    anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
                    width: 52; height: 32; radius: 16
                    color: reglages.mesures ? app.c.primary : app.c.surfaceContainerHighest
                    border { width: reglages.mesures ? 0 : 2; color: app.c.outline }
                    Rectangle {
                        property real cote: bascule.pressed ? 28 : reglages.mesures ? 24 : 16
                        width: cote; height: cote; radius: cote / 2
                        x: (reglages.mesures ? 36 : 16) - cote / 2; y: 16 - cote / 2
                        color: reglages.mesures ? app.c.onPrimary : app.c.outline
                        Behavior on x { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
                        Behavior on cote { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
                        Symbole { anchors.centerIn: parent; visible: reglages.mesures; text: "check"; font.pixelSize: 16; color: app.c.primary }
                    }
                }
                MouseArea { id: bascule; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: reglages.mesures = !reglages.mesures }
            }
        }
    }
}
