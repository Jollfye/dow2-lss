#include "launcher_text.h"

#include "final_stand_version.generated.h"

#include <iterator>

namespace lss_launcher {
namespace {

constexpr const wchar_t* kStatusText[][LauncherMessageCount] = {
    {
        L"Choose the folder that contains Dawn of War II: Retribution.",
        L"This folder does not contain the supported game executable.",
        L"Ready to install the mod.", L"The mod is installed.",
        L"Some mod files need repair. Reinstall to restore them.",
        L"Could not verify the installed mod files.", L"Working…",
        L"The mod is ready to play.", L"The mod was removed.",
        L"The operation could not finish. Close the game and check the selected folder.",
        L"Steam could not verify this game folder for Play.", L"Last Stand started through Steam.",
        L"Install the supported Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L" in this folder first.",
        L"Waiting for the game session to finish.",
        L"An update is ready to install.",
        L"Final Stand update detected — 100% compatibility is not guaranteed, but basic features are ready to install.",
        L"Final Stand update detected — mod is installed; 100% compatibility is not guaranteed on this version.",
        L"Final Stand update detected — an update is ready to install (100% compatibility is not guaranteed).",
        L"Update {v} is available. Click Update to download and install.",
        L"Downloading update {v}…",
        L"Verifying and applying update {v}…",
        L"Restarting updated launcher…",
        L"Updated to {v}. The mod is ready to play.",
        L"Updated launcher to {v}.",
        L"Update cancelled. You can still use the current version.",
        L"Close Dawn of War II before updating the mod.",
        L"Could not download update {v}. Check your connection or play the current version.",
        L"Update {v} failed integrity verification and was discarded.",
        L"Downloaded update {v} is invalid and was discarded.",
        L"Administrator permission is required to write to this folder.",
        L"Security software blocked saving the update. You can download it manually from GitHub.",
        L"Could not finish updating to {v}. You can still use the current version.",
        L"Enter a valid lobby invite link or 8-character hex code.",
        L"This invite link is for Last Stand Solo (LSS). Open it with LssLauncher.exe.",
        L"This invite link is for Final Stand (LSSFS). Open it with LssFsLauncher.exe.",
        L"Waiting for Steam and launching Dawn of War II to join the lobby…",
        L"Joining lobby in the running Dawn of War II session.",
        L"Dawn of War II is currently in a match or loading. Return to the main menu or lobby and try again.",
        L"Close the hero or wargear editor in Dawn of War II first, then try joining again.",
        L"Dawn of War II is still starting up. Wait until the main menu loads and try again.",
        L"Close the currently running Dawn of War II session first to join this lobby.",
        L"Lobby invite queued. Click Install to install the mod and join automatically.",
        L"Lobby invite queued. Click Update to update the mod and join automatically.",
        L"Lobby invite queued. Reinstall the mod to repair it and join automatically.",
        L"Lobby invite queued. Choose a valid Dawn of War II: Retribution folder first.",
        L"Could not deliver the lobby join request to Dawn of War II. Try again from the main menu."
    }, {
        L"Укажите папку Dawn of War II: Retribution.",
        L"В этой папке нет поддерживаемой версии игры.",
        L"Всё готово к установке мода.", L"Мод установлен.",
        L"Некоторые файлы повреждены или отсутствуют. Переустановите мод.",
        L"Не удалось проверить установленный мод.", L"Выполняется операция…",
        L"Мод готов к запуску.", L"Мод удалён.",
        L"Не удалось завершить операцию. Закройте игру и проверьте выбранную папку.",
        L"Steam не подтвердил эту папку игры для запуска.", L"Last Stand запущен через Steam.",
        L"Сначала установите поддерживаемую версию Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L" в эту папку.",
        L"Ожидание завершения игры.",
        L"Обновление готово к установке.",
        L"Обнаружена обновлённая версия Final Stand — 100% работа не гарантируется, но база готова к установке.",
        L"Обнаружена обновлённая версия Final Stand — мод установлен (100% работа на этой версии не гарантируется).",
        L"Обнаружена обновлённая версия Final Stand — готово обновление (100% работа не гарантируется).",
        L"Доступно обновление {v}. Нажмите «Обновить» для загрузки и установки.",
        L"Загрузка обновления {v}…",
        L"Проверка и установка обновления {v}…",
        L"Перезапуск обновлённого лаунчера…",
        L"Обновлено до {v}. Мод готов к запуску.",
        L"Лаунчер обновлён до {v}.",
        L"Обновление отменено. Можно продолжить пользоваться текущей версией.",
        L"Закройте Dawn of War II перед обновлением мода.",
        L"Не удалось загрузить обновление {v}. Проверьте сеть или играйте в текущую версию.",
        L"Обновление {v} не прошло проверку целостности и было отклонено.",
        L"Загруженный архив обновления {v} повреждён и отклонён.",
        L"Для записи в эту папку требуются права администратора.",
        L"Антивирус заблокировал сохранение обновления. Его можно скачать вручную с GitHub.",
        L"Не удалось завершить обновление до {v}. Можно продолжить пользоваться текущей версией.",
        L"Введите корректную ссылку-приглашение или 8-символьный код лобби.",
        L"Эта ссылка предназначена для Last Stand Solo (LSS). Откройте её в LssLauncher.exe.",
        L"Эта ссылка предназначена для Final Stand (LSSFS). Откройте её в LssFsLauncher.exe.",
        L"Ожидание Steam и запуск Dawn of War II для входа в лобби…",
        L"Подключение к лобби в запущенной Dawn of War II.",
        L"Сейчас в Dawn of War II идёт матч или загрузка. Вернитесь в главное меню или лобби и повторите попытку.",
        L"Сначала закройте редактор героя или снаряжения в Dawn of War II, затем повторите вход.",
        L"Dawn of War II ещё запускается. Дождитесь главного меню и повторите попытку.",
        L"Сначала закройте текущую запущенную сессию Dawn of War II, чтобы войти в это лобби.",
        L"Приглашение в лобби сохранено. Нажмите «Установить», чтобы установить мод и сразу подключиться.",
        L"Приглашение в лобби сохранено. Нажмите «Обновить», чтобы обновить мод и сразу подключиться.",
        L"Приглашение в лобби сохранено. Переустановите мод для восстановления и автоматического входа.",
        L"Приглашение в лобби сохранено. Сначала выберите подходящую папку Dawn of War II: Retribution.",
        L"Не удалось передать запрос на вход в Dawn of War II. Повторите попытку в главном меню."
    }, {
        L"Choisissez le dossier de Dawn of War II : Retribution.",
        L"Ce dossier ne contient pas une version compatible du jeu.",
        L"Le mod est prêt à être installé.", L"Le mod est installé.",
        L"Des fichiers sont manquants ou endommagés. Réinstallez le mod.",
        L"Impossible de vérifier les fichiers du mod.", L"Opération en cours…",
        L"Le mod est prêt à être lancé.", L"Le mod a été désinstallé.",
        L"L’opération a échoué. Fermez le jeu et vérifiez le dossier sélectionné.",
        L"Steam n’a pas pu vérifier le dossier du jeu.", L"Last Stand a été lancé via Steam.",
        L"Installez d’abord la version compatible de Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L" dans ce dossier.",
        L"En attente de la fin de la session de jeu.",
        L"Une mise à jour est prête à être installée.",
        L"Mise à jour de Final Stand détectée — compatibilité totale non garantie, mais l’installation de base est prête.",
        L"Mise à jour de Final Stand détectée — le mod est installé (compatibilité totale non garantie).",
        L"Mise à jour de Final Stand détectée — une mise à jour est prête (compatibilité totale non garantie).",
        L"La mise à jour {v} est disponible. Cliquez sur Mettre à jour pour télécharger et installer.",
        L"Téléchargement de la mise à jour {v}…",
        L"Vérification et installation de la mise à jour {v}…",
        L"Redémarrage du lanceur mis à jour…",
        L"Mis à jour vers {v}. Le mod est prêt à être lancé.",
        L"Lanceur mis à jour vers {v}.",
        L"Mise à jour annulée. Vous pouvez continuer à utiliser la version actuelle.",
        L"Fermez Dawn of War II avant de mettre à jour le mod.",
        L"Impossible de télécharger la mise à jour {v}. Vérifiez votre connexion ou lancez la version actuelle.",
        L"La mise à jour {v} a échoué à la vérification d’intégrité et a été ignorée.",
        L"L’archive de la mise à jour {v} est invalide et a été ignorée.",
        L"Des droits d’administrateur sont nécessaires pour écrire dans ce dossier.",
        L"Un logiciel de sécurité a bloqué l’enregistrement de la mise à jour. Vous pouvez la télécharger manuellement sur GitHub.",
        L"Impossible de terminer la mise à jour vers {v}. Vous pouvez continuer à utiliser la version actuelle.",
        L"Saisissez un lien d’invitation valide ou un code hexadécimal à 8 caractères.",
        L"Ce lien d’invitation est destiné à Last Stand Solo (LSS). Ouvrez-le avec LssLauncher.exe.",
        L"Ce lien d’invitation est destiné à Final Stand (LSSFS). Ouvrez-le avec LssFsLauncher.exe.",
        L"En attente de Steam et lancement de Dawn of War II pour rejoindre le salon…",
        L"Connexion au salon dans la session Dawn of War II en cours.",
        L"Dawn of War II est en partie ou en chargement. Revenez au menu principal ou au salon puis réessayez.",
        L"Fermez d’abord l’éditeur de héros ou d’équipement dans Dawn of War II, puis réessayez.",
        L"Dawn of War II est encore en cours de démarrage. Attendez le menu principal et réessayez.",
        L"Fermez d’abord la session Dawn of War II en cours pour rejoindre ce salon.",
        L"Invitation en file d’attente. Cliquez sur Installer pour installer le mod et rejoindre automatiquement.",
        L"Invitation en file d’attente. Cliquez sur Mettre à jour pour mettre à jour le mod et rejoindre automatiquement.",
        L"Invitation en file d’attente. Réinstallez le mod pour le réparer et rejoindre automatiquement.",
        L"Invitation en file d’attente. Sélectionnez d’abord un dossier Dawn of War II : Retribution valide.",
        L"Impossible d’envoyer la demande de connexion à Dawn of War II. Réessayez depuis le menu principal."
    }, {
        L"Wähle den Ordner von Dawn of War II: Retribution aus.",
        L"Dieser Ordner enthält keine unterstützte Spielversion.",
        L"Die Mod kann installiert werden.", L"Die Mod ist installiert.",
        L"Dateien fehlen oder sind beschädigt. Installiere die Mod erneut.",
        L"Die Mod-Dateien konnten nicht geprüft werden.", L"Vorgang läuft…",
        L"Die Mod kann gestartet werden.", L"Die Mod wurde entfernt.",
        L"Der Vorgang ist fehlgeschlagen. Schließe das Spiel und prüfe den gewählten Ordner.",
        L"Steam konnte den Spielordner nicht prüfen.", L"Last Stand wurde über Steam gestartet.",
        L"Installiere zunächst die unterstützte Version von Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L" in diesem Ordner.",
        L"Die Spielsitzung wird noch beendet.",
        L"Ein Update kann installiert werden.",
        L"Final-Stand-Update erkannt — 100 % Kompatibilität wird nicht garantiert, Grundfunktionen sind bereit.",
        L"Final-Stand-Update erkannt — die Mod ist installiert (100 % Kompatibilität nicht garantiert).",
        L"Final-Stand-Update erkannt — ein Update steht bereit (100 % Kompatibilität nicht garantiert).",
        L"Update {v} ist verfügbar. Klicke auf Aktualisieren, um es herunterzuladen und zu installieren.",
        L"Update {v} wird heruntergeladen…",
        L"Update {v} wird überprüft und angewendet…",
        L"Aktualisierter Launcher wird neu gestartet…",
        L"Auf {v} aktualisiert. Die Mod kann gestartet werden.",
        L"Launcher auf {v} aktualisiert.",
        L"Update abgebrochen. Du kannst die aktuelle Version weiterhin nutzen.",
        L"Schließe Dawn of War II, bevor du die Mod aktualisierst.",
        L"Update {v} konnte nicht heruntergeladen werden. Prüfe deine Verbindung oder spiele die aktuelle Version.",
        L"Die Integritätsprüfung für Update {v} ist fehlgeschlagen; die Datei wurde verworfen.",
        L"Das heruntergeladene Update {v} ist ungültig und wurde verworfen.",
        L"Zum Schreiben in diesen Ordner sind Administratorrechte erforderlich.",
        L"Sicherheitssoftware hat das Speichern des Updates blockiert. Du kannst es manuell von GitHub herunterladen.",
        L"Das Update auf {v} konnte nicht abgeschlossen werden. Du kannst die aktuelle Version weiterhin nutzen.",
        L"Gib einen gültigen Einladungslink oder 8-stelligen Hex-Code ein.",
        L"Dieser Einladungslink ist für Last Stand Solo (LSS). Öffne ihn mit LssLauncher.exe.",
        L"Dieser Einladungslink ist für Final Stand (LSSFS). Öffne ihn mit LssFsLauncher.exe.",
        L"Warte auf Steam und starte Dawn of War II, um der Lobby beizutreten…",
        L"Trete der Lobby in der laufenden Dawn-of-War-II-Sitzung bei.",
        L"Dawn of War II befindet sich in einem Match oder lädt. Kehre ins Hauptmenü oder in die Lobby zurück und versuche es erneut.",
        L"Schließe zuerst den Helden- oder Ausrüstungseditor in Dawn of War II und versuche es erneut.",
        L"Dawn of War II startet noch. Warte bis zum Hauptmenü und versuche es erneut.",
        L"Schließe zuerst die laufende Dawn-of-War-II-Sitzung, um dieser Lobby beizutreten.",
        L"Lobby-Einladung vorgemerkt. Klicke auf Installieren, um die Mod zu installieren und automatisch beizutreten.",
        L"Lobby-Einladung vorgemerkt. Klicke auf Aktualisieren, um die Mod zu aktualisieren und automatisch beizutreten.",
        L"Lobby-Einladung vorgemerkt. Installiere die Mod erneut, um sie zu reparieren und automatisch beizutreten.",
        L"Lobby-Einladung vorgemerkt. Wähle zuerst einen gültigen Ordner für Dawn of War II: Retribution.",
        L"Die Beitrittsanfrage konnte nicht an Dawn of War II gesendet werden. Versuche es im Hauptmenü erneut."
    }, {
        L"Elige la carpeta de Dawn of War II: Retribution.",
        L"Esta carpeta no contiene una versión compatible del juego.",
        L"El mod está listo para instalarse.", L"El mod está instalado.",
        L"Faltan archivos o están dañados. Vuelve a instalar el mod.",
        L"No se pudieron comprobar los archivos del mod.", L"Operación en curso…",
        L"El mod está listo para jugar.", L"El mod se ha eliminado.",
        L"La operación no pudo completarse. Cierra el juego y comprueba la carpeta seleccionada.",
        L"Steam no pudo verificar la carpeta del juego.", L"Last Stand se ha iniciado a través de Steam.",
        L"Instala primero la versión compatible de Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L" en esta carpeta.",
        L"Esperando a que termine la sesión de juego.",
        L"Hay una actualización lista para instalarse.",
        L"Se detectó una actualización de Final Stand — compatibilidad total no garantizada, pero listo para instalar.",
        L"Se detectó una actualización de Final Stand — el mod está instalado (compatibilidad total no garantizada).",
        L"Se detectó una actualización de Final Stand — actualización lista (compatibilidad total no garantizada).",
        L"La actualización {v} está disponible. Pulsa Actualizar para descargar e instalar.",
        L"Descargando actualización {v}…",
        L"Verificando y aplicando la actualización {v}…",
        L"Reiniciando el lanzador actualizado…",
        L"Actualizado a {v}. El mod está listo para jugar.",
        L"Lanzador actualizado a {v}.",
        L"Actualización cancelada. Puedes seguir usando la versión actual.",
        L"Cierra Dawn of War II antes de actualizar el mod.",
        L"No se pudo descargar la actualización {v}. Comprueba tu conexión o juega con la versión actual.",
        L"La actualización {v} no superó la verificación de integridad y se descartó.",
        L"El paquete descargado {v} no es válido y se descartó.",
        L"Se necesitan permisos de administrador para escribir en esta carpeta.",
        L"El software de seguridad bloqueó el guardado de la actualización. Puedes descargarla manualmente desde GitHub.",
        L"No se pudo completar la actualización a {v}. Puedes seguir usando la versión actual.",
        L"Introduce un enlace de invitación válido o un código hexadecimal de 8 caracteres.",
        L"Este enlace es para Last Stand Solo (LSS). Ábrelo con LssLauncher.exe.",
        L"Este enlace es para Final Stand (LSSFS). Ábrelo con LssFsLauncher.exe.",
        L"Esperando a Steam e iniciando Dawn of War II para unirte a la sala…",
        L"Uniéndose a la sala en la sesión de Dawn of War II en ejecución.",
        L"Dawn of War II está en una partida o cargando. Vuelve al menú principal o a la sala e inténtalo de nuevo.",
        L"Cierra primero el editor de héroe o equipo en Dawn of War II e inténtalo de nuevo.",
        L"Dawn of War II todavía se está iniciando. Espera al menú principal e inténtalo de nuevo.",
        L"Cierra primero la sesión actual de Dawn of War II para unirte a esta sala.",
        L"Invitación en cola. Pulsa Instalar para instalar el mod y unirte automáticamente.",
        L"Invitación en cola. Pulsa Actualizar para actualizar el mod y unirte automáticamente.",
        L"Invitación en cola. Reinstala el mod para repararlo y unirte automáticamente.",
        L"Invitación en cola. Selecciona primero una carpeta válida de Dawn of War II: Retribution.",
        L"No se pudo enviar la solicitud de unión a Dawn of War II. Inténtalo de nuevo desde el menú principal."
    }, {
        L"Seleziona la cartella di Dawn of War II: Retribution.",
        L"Questa cartella non contiene una versione compatibile del gioco.",
        L"La mod è pronta per l’installazione.", L"La mod è installata.",
        L"Alcuni file sono mancanti o danneggiati. Reinstalla la mod.",
        L"Impossibile verificare i file della mod.", L"Operazione in corso…",
        L"La mod è pronta per essere avviata.", L"La mod è stata rimossa.",
        L"Operazione non riuscita. Chiudi il gioco e controlla la cartella selezionata.",
        L"Steam non ha potuto verificare la cartella del gioco.", L"Last Stand è stato avviato tramite Steam.",
        L"Installa prima la versione compatibile di Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L" in questa cartella.",
        L"In attesa della fine della sessione di gioco.",
        L"È disponibile un aggiornamento.",
        L"Rilevato aggiornamento di Final Stand — compatibilità totale non garantita, ma pronto per l’installazione.",
        L"Rilevato aggiornamento di Final Stand — mod installata (compatibilità totale non garantita).",
        L"Rilevato aggiornamento di Final Stand — aggiornamento pronto (compatibilità totale non garantita).",
        L"È disponibile l’aggiornamento {v}. Fai clic su Aggiorna per scaricare e installare.",
        L"Download dell’aggiornamento {v}…",
        L"Verifica e applicazione dell’aggiornamento {v}…",
        L"Riavvio del launcher aggiornato…",
        L"Aggiornato alla versione {v}. La mod è pronta per essere avviata.",
        L"Launcher aggiornato alla versione {v}.",
        L"Aggiornamento annullato. Puoi continuare a usare la versione attuale.",
        L"Chiudi Dawn of War II prima di aggiornare la mod.",
        L"Impossibile scaricare l’aggiornamento {v}. Controlla la connessione o usa la versione attuale.",
        L"L’aggiornamento {v} non ha superato la verifica di integrità ed è stato scartato.",
        L"L’archivio scaricato {v} non è valido ed è stato scartato.",
        L"Sono necessari i privilegi di amministratore per scrivere in questa cartella.",
        L"Il software di sicurezza ha bloccato il salvataggio dell’aggiornamento. Puoi scaricarlo manualmente da GitHub.",
        L"Impossibile completare l’aggiornamento a {v}. Puoi continuare a usare la versione attuale.",
        L"Inserisci un link d’invito valido o un codice esadecimale di 8 caratteri.",
        L"Questo link d’invito è per Last Stand Solo (LSS). Aprilo con LssLauncher.exe.",
        L"Questo link d’invito è per Final Stand (LSSFS). Aprilo con LssFsLauncher.exe.",
        L"In attesa di Steam e avvio di Dawn of War II per entrare nella lobby…",
        L"Accesso alla lobby nella sessione di Dawn of War II già avviata.",
        L"Dawn of War II è in partita o in caricamento. Torna al menu principale o alla lobby e riprova.",
        L"Chiudi prima l’editor eroe o equipaggiamento in Dawn of War II, poi riprova.",
        L"Dawn of War II si sta ancora avviando. Attendi il menu principale e riprova.",
        L"Chiudi prima la sessione corrente di Dawn of War II per entrare in questa lobby.",
        L"Invito lobby in coda. Fai clic su Installa per installare la mod ed entrare automaticamente.",
        L"Invito lobby in coda. Fai clic su Aggiorna per aggiornare la mod ed entrare automaticamente.",
        L"Invito lobby in coda. Reinstalla la mod per ripararla ed entrare automaticamente.",
        L"Invito lobby in coda. Seleziona prima una cartella valida di Dawn of War II: Retribution.",
        L"Impossibile inviare la richiesta di accesso a Dawn of War II. Riprova dal menu principale."
    }, {
        L"Vyber složku hry Dawn of War II: Retribution.",
        L"Tato složka neobsahuje podporovanou verzi hry.",
        L"Mod je připraven k instalaci.", L"Mod je nainstalován.",
        L"Některé soubory chybí nebo jsou poškozené. Přeinstaluj mod.",
        L"Soubory modu se nepodařilo ověřit.", L"Probíhá operace…",
        L"Mod je připraven ke spuštění.", L"Mod byl odebrán.",
        L"Operaci se nepodařilo dokončit. Ukonči hru a zkontroluj vybranou složku.",
        L"Steam nemohl ověřit složku hry.", L"Last Stand byl spuštěn prostřednictvím služby Steam.",
        L"Nejprve do této složky nainstaluj podporovanou verzi Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L".",
        L"Čeká se na ukončení hry.",
        L"Aktualizace je připravena k instalaci.",
        L"Zjištěna aktualizace Final Stand — 100% kompatibilita není zaručena, ale základ je připraven k instalaci.",
        L"Zjištěna aktualizace Final Stand — mod je nainstalován (100% kompatibilita není zaručena).",
        L"Zjištěna aktualizace Final Stand — aktualizace je připravena (100% kompatibilita není zaručena).",
        L"Je dostupná aktualizace {v}. Klikni na Aktualizovat pro stažení a instalaci.",
        L"Stahování aktualizace {v}…",
        L"Ověřování a instalace aktualizace {v}…",
        L"Restartování aktualizovaného spouštěče…",
        L"Aktualizováno na {v}. Mod je připraven ke spuštění.",
        L"Spouštěč byl aktualizován na {v}.",
        L"Aktualizace zrušena. Můžeš nadále používat stávající verzi.",
        L"Před aktualizací modu ukonči Dawn of War II.",
        L"Aktualizaci {v} se nepodařilo stáhnout. Zkontroluj připojení nebo pokračuj se stávající verzí.",
        L"Aktualizace {v} neprošla kontrolou integrity a byla zahozena.",
        L"Stažený balíček {v} je neplatný a byl zahozen.",
        L"Pro zápis do této složky jsou vyžadována oprávnění správce.",
        L"Bezpečnostní software zablokoval uložení aktualizace. Můžeš ji stáhnout ručně z GitHubu.",
        L"Aktualizaci na {v} se nepodařilo dokončit. Můžeš nadále používat stávající verzi.",
        L"Zadej platný odkaz na pozvánku nebo 8znakový hexadecimální kód.",
        L"Tento odkaz patří k Last Stand Solo (LSS). Otevři ho pomocí LssLauncher.exe.",
        L"Tento odkaz patří k Final Stand (LSSFS). Otevři ho pomocí LssFsLauncher.exe.",
        L"Čekání na Steam a spouštění Dawn of War II pro připojení do lobby…",
        L"Připojování do lobby v běžící hře Dawn of War II.",
        L"Dawn of War II právě běží v zápase nebo se načítá. Vrať se do hlavní nabídky či lobby a zkus to znovu.",
        L"Nejprve zavři editor hrdiny nebo výbavy v Dawn of War II a pak to zkus znovu.",
        L"Dawn of War II se stále spouští. Počkej na načtení hlavní nabídky a zkus to znovu.",
        L"Nejprve ukonči běžící instanci Dawn of War II, abys se mohl připojit do tohoto lobby.",
        L"Pozvánka do lobby čeká. Klikni na Nainstalovat pro instalaci modu a automatické připojení.",
        L"Pozvánka do lobby čeká. Klikni na Aktualizovat pro aktualizaci modu a automatické připojení.",
        L"Pozvánka do lobby čeká. Přeinstaluj mod pro opravu a automatické připojení.",
        L"Pozvánka do lobby čeká. Nejprve vyber platnou složku Dawn of War II: Retribution.",
        L"Nepodařilo se doručit požadavek na připojení do Dawn of War II. Zkus to znovu z hlavní nabídky."
    }, {
        L"請選擇《Dawn of War II: Retribution》的遊戲資料夾。",
        L"這個資料夾沒有受支援的遊戲版本。",
        L"已準備好安裝模組。", L"已安裝模組。",
        L"部分檔案遺失或損毀。請重新安裝模組。",
        L"無法驗證已安裝的模組檔案。", L"處理中…",
        L"模組已可遊玩。", L"已移除模組。",
        L"無法完成操作。請關閉遊戲並確認所選的資料夾。",
        L"Steam 無法驗證這個遊戲資料夾。", L"已透過 Steam 啟動 Last Stand。",
        L"請先在這個資料夾安裝受支援的 Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L"。",
        L"正在等待遊戲結束。",
        L"更新已準備好安裝。",
        L"偵測到 Final Stand 更新 — 無法保證 100% 相容，但基本功能已可安裝。",
        L"偵測到 Final Stand 更新 — 模組已安裝（無法保證此版本 100% 相容）。",
        L"偵測到 Final Stand 更新 — 更新已就緒（無法保證 100% 相容）。",
        L"有可用的更新 {v}。點擊「更新」以下載並安裝。",
        L"正在下載更新 {v}…",
        L"正在驗證並套用更新 {v}…",
        L"正在重新啟動更新後的啟動器…",
        L"已更新至 {v}。模組已可遊玩。",
        L"啟動器已更新至 {v}。",
        L"已取消更新。您仍可繼續使用目前版本。",
        L"更新模組前請先關閉 Dawn of War II。",
        L"無法下載更新 {v}。請檢查網路連線，或繼續使用目前版本。",
        L"更新 {v} 未通過完整性驗證，已捨棄。",
        L"下載的更新檔案 {v} 無效，已捨棄。",
        L"寫入此資料夾需要系統管理員權限。",
        L"安全性軟體已封鎖儲存更新檔案。您可以從 GitHub 手動下載。",
        L"無法完成更新至 {v}。您仍可繼續使用目前版本。",
        L"請輸入有效的邀請連結或 8 位十六進位代碼。",
        L"此邀請連結適用於 Last Stand Solo（LSS）。請使用 LssLauncher.exe 開啟。",
        L"此邀請連結適用於 Final Stand（LSSFS）。請使用 LssFsLauncher.exe 開啟。",
        L"正在等待 Steam 並啟動 Dawn of War II 以加入大廳…",
        L"正在透過執行中的 Dawn of War II 加入大廳。",
        L"Dawn of War II 目前正在對戰或載入中。請返回主選單或大廳後再試一次。",
        L"請先關閉 Dawn of War II 中的英雄或裝備編輯器，然後再嘗試加入。",
        L"Dawn of War II 仍在啟動中。請等待主選單載入完成後再試。",
        L"請先關閉目前執行中的 Dawn of War II，再加入這個大廳。",
        L"大廳邀請已排程。點擊「安裝」以安裝模組並自動加入。",
        L"大廳邀請已排程。點擊「更新」以更新模組並自動加入。",
        L"大廳邀請已排程。請重新安裝模組以修復並自動加入。",
        L"大廳邀請已排程。請先選擇有效的《Dawn of War II: Retribution》資料夾。",
        L"無法將加入大廳的要求傳送至 Dawn of War II。請在主選單再試一次。"
    }, {
        L"Wybierz folder gry Dawn of War II: Retribution.",
        L"Ten folder nie zawiera obsługiwanej wersji gry.",
        L"Mod jest gotowy do instalacji.", L"Mod jest zainstalowany.",
        L"Brakuje plików lub są uszkodzone. Zainstaluj mod ponownie.",
        L"Nie udało się zweryfikować plików moda.", L"Operacja w toku…",
        L"Mod jest gotowy do uruchomienia.", L"Mod został usunięty.",
        L"Nie udało się zakończyć operacji. Zamknij grę i sprawdź wybrany folder.",
        L"Steam nie mógł zweryfikować folderu gry.", L"Uruchomiono Last Stand przez Steam.",
        L"Najpierw zainstaluj obsługiwaną wersję Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L" w tym folderze.",
        L"Oczekiwanie na zakończenie sesji gry.",
        L"Aktualizacja jest gotowa do zainstalowania.",
        L"Wykryto aktualizację Final Stand — 100% zgodności nie jest gwarantowane, ale baza jest gotowa do instalacji.",
        L"Wykryto aktualizację Final Stand — mod jest zainstalowany (100% zgodności nie jest gwarantowane).",
        L"Wykryto aktualizację Final Stand — aktualizacja gotowa (100% zgodności nie jest gwarantowane).",
        L"Dostępna jest aktualizacja {v}. Kliknij Zaktualizuj, aby pobrać i zainstalować.",
        L"Pobieranie aktualizacji {v}…",
        L"Weryfikowanie i instalowanie aktualizacji {v}…",
        L"Ponowne uruchamianie zaktualizowanego launchera…",
        L"Zaktualizowano do {v}. Mod jest gotowy do uruchomienia.",
        L"Launcher został zaktualizowany do {v}.",
        L"Aktualizacja anulowana. Nadal możesz korzystać z obecnej wersji.",
        L"Zamknij Dawn of War II przed aktualizacją moda.",
        L"Nie udało się pobrać aktualizacji {v}. Sprawdź połączenie lub zagraj w obecną wersję.",
        L"Aktualizacja {v} nie przeszła weryfikacji integralności i została odrzucona.",
        L"Pobrany pakiet {v} jest nieprawidłowy i został odrzucony.",
        L"Zapis w tym folderze wymaga uprawnień administratora.",
        L"Oprogramowanie zabezpieczające zablokowało zapisanie aktualizacji. Możesz pobrać ją ręcznie z GitHuba.",
        L"Nie udało się ukończyć aktualizacji do {v}. Nadal możesz korzystać z obecnej wersji.",
        L"Wpisz prawidłowy link z zaproszeniem lub 8-znakowy kod szesnastkowy.",
        L"Ten link dotyczy Last Stand Solo (LSS). Otwórz go w LssLauncher.exe.",
        L"Ten link dotyczy Final Stand (LSSFS). Otwórz go w LssFsLauncher.exe.",
        L"Oczekiwanie na Steam i uruchamianie Dawn of War II w celu dołączenia do lobby…",
        L"Dołączanie do lobby w uruchomionej grze Dawn of War II.",
        L"Dawn of War II jest obecnie w meczu lub na ekranie ładowania. Wróć do menu głównego lub lobby i spróbuj ponownie.",
        L"Najpierw zamknij edytor bohatera lub ekwipunku w Dawn of War II, a następnie spróbuj ponownie.",
        L"Dawn of War II nadal się uruchamia. Poczekaj na menu główne i spróbuj ponownie.",
        L"Najpierw zamknij aktualnie uruchomioną sesję Dawn of War II, aby dołączyć do tego lobby.",
        L"Zaproszenie do lobby zapisane. Kliknij Zainstaluj, aby zainstalować mod i dołączyć automatycznie.",
        L"Zaproszenie do lobby zapisane. Kliknij Zaktualizuj, aby zaktualizować mod i dołączyć automatycznie.",
        L"Zaproszenie do lobby zapisane. Zainstaluj mod ponownie, aby go naprawić i dołączyć automatycznie.",
        L"Zaproszenie do lobby zapisane. Najpierw wybierz prawidłowy folder Dawn of War II: Retribution.",
        L"Nie udało się przekazać żądania dołączenia do Dawn of War II. Spróbuj ponownie z menu głównego."
    }, {
        L"Válaszd ki a Dawn of War II: Retribution mappáját.",
        L"A mappa nem tartalmaz támogatott játékverziót.",
        L"A mod telepítésre kész.", L"A mod telepítve van.",
        L"Egyes fájlok hiányoznak vagy sérültek. Telepítsd újra a modot.",
        L"A mod fájljai nem ellenőrizhetők.", L"Művelet folyamatban…",
        L"A mod indításra kész.", L"A mod eltávolítva.",
        L"A művelet sikertelen. Zárd be a játékot, és ellenőrizd a kiválasztott mappát.",
        L"A Steam nem tudta ellenőrizni a játék mappáját.", L"A Last Stand elindult a Steamen keresztül.",
        L"Először telepítsd a támogatott Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L" verziót ebbe a mappába.",
        L"Várakozás a játék befejezésére.",
        L"A frissítés telepítésre kész.",
        L"Final Stand frissítés észlelve — 100%-os kompatibilitás nem garantált, de az alapverzió telepíthető.",
        L"Final Stand frissítés észlelve — a mod telepítve van (100%-os kompatibilitás nem garantált).",
        L"Final Stand frissítés észlelve — frissítés telepítésre kész (100%-os kompatibilitás nem garantált).",
        L"Elérhető a(z) {v} frissítés. Kattints a Frissítés gombra a letöltéshez és telepítéshez.",
        L"A(z) {v} frissítés letöltése…",
        L"A(z) {v} frissítés ellenőrzése és telepítése…",
        L"A frissített indító újraindítása…",
        L"Frissítve a(z) {v} verzióra. A mod indításra kész.",
        L"Az indító frissítve lett a(z) {v} verzióra.",
        L"A frissítés megszakítva. Továbbra is használhatod a jelenlegi verziót.",
        L"A mod frissítése előtt zárd be a Dawn of War II-t.",
        L"Nem sikerült letölteni a(z) {v} frissítést. Ellenőrizd a kapcsolatot, vagy használd a jelenlegi verziót.",
        L"A(z) {v} frissítés nem ment át az integritás-ellenőrzésen, ezért el lett vetve.",
        L"A letöltött {v} csomag érvénytelen, ezért el lett vetve.",
        L"A mappába való íráshoz rendszergazdai jogosultság szükséges.",
        L"A biztonsági szoftver blokkolta a frissítés mentését. Manuálisan letöltheted a GitHubról.",
        L"Nem sikerült befejezni a(z) {v} frissítést. Továbbra is használhatod a jelenlegi verziót.",
        L"Adj meg egy érvényes meghívólinket vagy 8 karakteres hexadecimális kódot.",
        L"Ez a meghívólink a Last Stand Solo (LSS) modhoz tartozik. Nyisd meg az LssLauncher.exe segítségével.",
        L"Ez a meghívólink a Final Stand (LSSFS) modhoz tartozik. Nyisd meg az LssFsLauncher.exe segítségével.",
        L"Várakozás a Steamre és a Dawn of War II indítására a lobbihoz való csatlakozáshoz…",
        L"Csatlakozás a lobbihoz a futó Dawn of War II munkamenetben.",
        L"A Dawn of War II jelenleg meccsben van vagy tölt. Térj vissza a főmenübe vagy a lobbiba, és próbáld újra.",
        L"Először zárd be a hős- vagy felszerelésszerkesztőt a Dawn of War II-ben, majd próbáld újra.",
        L"A Dawn of War II még indul. Várd meg a főmenüt, majd próbáld újra.",
        L"Először zárd be a jelenleg futó Dawn of War II példányt, hogy csatlakozhass ehhez a lobbihoz.",
        L"Lobbimeghívó félretéve. Kattints a Telepítés gombra a mod telepítéséhez és az automatikus csatlakozáshoz.",
        L"Lobbimeghívó félretéve. Kattints a Frissítés gombra a mod frissítéséhez és az automatikus csatlakozáshoz.",
        L"Lobbimeghívó félretéve. Telepítsd újra a modot a javításhoz és az automatikus csatlakozáshoz.",
        L"Lobbimeghívó félretéve. Először válassz egy érvényes Dawn of War II: Retribution mappát.",
        L"Nem sikerült elküldeni a csatlakozási kérést a Dawn of War II felé. Próbáld újra a főmenüből."
    }
};
static_assert(std::size(kStatusText) == static_cast<unsigned>(LauncherLanguage::Count));

constexpr bool AllMessagesTranslated() {
    for (const auto& language : kStatusText)
        for (const auto* message : language)
            if (!message || !*message) return false;
    return true;
}
static_assert(AllMessagesTranslated());

constexpr const wchar_t* kRemoveConfirmText[][2] = {
    {
        L"Remove this mod from the game folder?\n\nYour settings (INI) will be kept.",
        L"Remove this mod and permanently delete your settings (INI) from the game folder?"
    }, {
        L"Удалить мод из папки игры?\n\nВаши настройки (INI) будут сохранены.",
        L"Удалить мод и безвозвратно удалить ваши настройки (INI) из папки игры?"
    }, {
        L"Supprimer ce mod du dossier du jeu ?\n\nVos réglages (INI) seront conservés.",
        L"Supprimer ce mod et effacer définitivement vos réglages (INI) du dossier du jeu ?"
    }, {
        L"Diese Mod aus dem Spielordner entfernen?\n\nDeine Einstellungen (INI) bleiben erhalten.",
        L"Diese Mod entfernen und deine Einstellungen (INI) dauerhaft aus dem Spielordner löschen?"
    }, {
        L"¿Eliminar este mod de la carpeta del juego?\n\nTus ajustes (INI) se conservarán.",
        L"¿Eliminar este mod y borrar permanentemente tus ajustes (INI) de la carpeta del juego?"
    }, {
        L"Rimuovere questa mod dalla cartella del gioco?\n\nLe tue impostazioni (INI) verranno mantenute.",
        L"Rimuovere questa mod ed eliminare definitivamente le tue impostazioni (INI) dalla cartella del gioco?"
    }, {
        L"Odebrat tento mod ze složky hry?\n\nTvoje nastavení (INI) zůstane zachováno.",
        L"Odebrat tento mod a trvale odstranit tvoje nastavení (INI) ze složky hry?"
    }, {
        L"確定要從遊戲資料夾移除此模組嗎？\n\n您的設定（INI）將會保留。",
        L"確定要從遊戲資料夾移除此模組並永久刪除您的設定（INI）嗎？"
    }, {
        L"Usunąć ten mod z folderu gry?\n\nTwoje ustawienia (INI) zostaną zachowane.",
        L"Usunąć ten mod i trwale usunąć Twoje ustawienia (INI) z folderu gry?"
    }, {
        L"Eltávolítod ezt a modot a játékmappából?\n\nA beállításaid (INI) megmaradnak.",
        L"Eltávolítod ezt a modot, és véglegesen törlöd a beállításaidat (INI) a játékmappából?"
    }
};
static_assert(std::size(kRemoveConfirmText) == static_cast<unsigned>(LauncherLanguage::Count));

constexpr bool AllRemoveConfirmTranslated() {
    for (const auto& language : kRemoveConfirmText)
        for (const auto* message : language)
            if (!message || !*message) return false;
    return true;
}
static_assert(AllRemoveConfirmTranslated());

constexpr const wchar_t* kElevationConfirmText[] = {
    L"Administrator permission is required to update files in the selected folder.\n\nThe update has already been verified. Continue with elevation?",
    L"Для обновления файлов в выбранной папке требуются права администратора.\n\nОбновление уже проверено. Продолжить с повышением прав?",
    L"Des droits d’administrateur sont nécessaires pour mettre à jour les fichiers dans le dossier sélectionné.\n\nLa mise à jour a déjà été vérifiée. Continuer avec élévation ?",
    L"Zum Aktualisieren der Dateien im gewählten Ordner sind Administratorrechte erforderlich.\n\nDas Update wurde bereits überprüft. Mit erhöhten Rechten fortfahren?",
    L"Se necesitan permisos de administrador para actualizar los archivos en la carpeta seleccionada.\n\nLa actualización ya se ha verificado. ¿Continuar con elevación?",
    L"Sono necessari i privilegi di amministratore per aggiornare i file nella cartella selezionata.\n\nL’aggiornamento è già stato verificato. Continuare con privilegi elevati?",
    L"K aktualizaci souborů ve vybrané složce jsou vyžadována oprávnění správce.\n\nAktualizace už byla ověřena. Pokračovat se zvýšenými oprávněními?",
    L"更新所選資料夾中的檔案需要系統管理員權限。\n\n更新檔案已驗證完成。要以系統管理員權限繼續嗎？",
    L"Aktualizacja plików w wybranym folderze wymaga uprawnień administratora.\n\nAktualizacja została już zweryfikowana. Kontynuować z podwyższonymi uprawnieniami?",
    L"A kiválasztott mappában lévő fájlok frissítéséhez rendszergazdai jogosultság szükséges.\n\nA frissítés ellenőrzése már megtörtént. Folytatod rendszergazdai jogosultsággal?"
};
static_assert(std::size(kElevationConfirmText) == static_cast<unsigned>(LauncherLanguage::Count));

constexpr const wchar_t* kManualDownloadPromptText[] = {
    L"Automatic update could not write to this folder.\n\nOpen the GitHub release page in your browser to download manually?",
    L"Автообновление не смогло записать файлы в эту папку.\n\nОткрыть страницу релиза на GitHub в браузере для ручной загрузки?",
    L"La mise à jour automatique n’a pas pu écrire dans ce dossier.\n\nOuvrir la page de version GitHub dans votre navigateur pour télécharger manuellement ?",
    L"Das automatische Update konnte nicht in diesen Ordner schreiben.\n\nDie GitHub-Release-Seite im Browser zum manuellen Herunterladen öffnen?",
    L"La actualización automática no pudo escribir en esta carpeta.\n\n¿Abrir la página de lanzamiento de GitHub en el navegador para descargar manualmente?",
    L"L’aggiornamento automatico non ha potuto scrivere in questa cartella.\n\nAprire la pagina della release su GitHub nel browser per scaricare manualmente?",
    L"Automatická aktualizace nemohla zapisovat do této složky.\n\nOtevřít stránku vydání na GitHubu v prohlížeči pro ruční stažení?",
    L"自動更新無法寫入此資料夾。\n\n要在瀏覽器中開啟 GitHub 發佈頁面進行手動下載嗎？",
    L"Automatyczna aktualizacja nie mogła zapisać plików w tym folderze.\n\nOtworzyć stronę wydania na GitHubie w przeglądarce, aby pobrać ręcznie?",
    L"Az automatikus frissítés nem tudott ebbe a mappába írni.\n\nMegnyitod a GitHub kiadási oldalt a böngészőben a manuális letöltéshez?"
};
static_assert(std::size(kManualDownloadPromptText) == static_cast<unsigned>(LauncherLanguage::Count));

constexpr bool AllPromptsTranslated() {
    for (const auto* text : kElevationConfirmText)
        if (!text || !*text) return false;
    for (const auto* text : kManualDownloadPromptText)
        if (!text || !*text) return false;
    return true;
}
static_assert(AllPromptsTranslated());

unsigned SafeLanguageIndex(LauncherLanguage language) {
    const unsigned index = static_cast<unsigned>(language);
    return index < static_cast<unsigned>(LauncherLanguage::Count) ? index : 0u;
}

} // namespace

const wchar_t* LauncherMessageText(LauncherLanguage language, LauncherMessage message) {
    return kStatusText[SafeLanguageIndex(language)][message];
}

std::wstring FormatLauncherTagMessage(LauncherLanguage language, LauncherMessage message, const std::wstring& tag) {
    std::wstring text = LauncherMessageText(language, message);
    const size_t pos = text.find(L"{v}");
    if (pos != std::wstring::npos) {
        text.replace(pos, 3u, tag);
    }
    return text;
}

const wchar_t* LauncherRemoveConfirmText(LauncherLanguage language, bool delete_settings) {
    return kRemoveConfirmText[SafeLanguageIndex(language)][delete_settings ? 1 : 0];
}

const wchar_t* LauncherElevationConfirmText(LauncherLanguage language) {
    return kElevationConfirmText[SafeLanguageIndex(language)];
}

const wchar_t* LauncherManualDownloadPromptText(LauncherLanguage language) {
    return kManualDownloadPromptText[SafeLanguageIndex(language)];
}

} // namespace lss_launcher
