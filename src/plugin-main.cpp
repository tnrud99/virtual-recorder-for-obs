#include <obs-module.h>
#include <obs-frontend-api.h>
#include <QAction>
#include <QDockWidget>
#include <QList>
#include <QMainWindow>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include "dock-widget.hpp"
#include "youtube-controller.hpp"
#include "scene-manager.hpp"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("virtuedit-obs", "en-US")

// OBS deletes its main window, and these with it, before it unloads plugins.
static QPointer<VirtuEditDock> dock;
static YouTubeController *ytController = nullptr;
static SceneManager *sceneMgr = nullptr;
static QPointer<QMainWindow> mainWindow;
static QPointer<QDockWidget> dockWrapper;
static QPointer<QAction> toolsMenuAction;
static bool obsClosing = false;
static bool finishedLoading = false;
static bool collectionSwitched = false;
static int startupRaiseGeneration = 0;
static const char *BROWSER_SOURCE_NAME = "Virtual Recorder Player Controls";
static const char *PREVIOUS_BROWSER_SOURCE_NAME =
	"Control YouTube Here While Recording";
static const char *OLDER_PREVIOUS_BROWSER_SOURCE_NAME_2 =
	"Watch YouTube Here for Sync";
static const char *OLDER_PREVIOUS_BROWSER_SOURCE_NAME =
	"Virtual Recorder Synced Player";
static const char *OLDER_BROWSER_SOURCE_NAME_VR =
	"Virtual Recorder YouTube Player";
static const char *LEGACY_BROWSER_SOURCE_NAME = "VirtuEdit YouTube Player";
static const char *OLDER_BROWSER_SOURCE_NAME = "VirtuEdit - Watch Video";
static const char *OLDEST_BROWSER_SOURCE_NAME = "VirtuEdit-YouTube";
static constexpr int DOCK_MIN_WIDTH = 360;
static constexpr int DOCK_DEFAULT_WIDTH = 400;

static QDockWidget *find_dock_wrapper(QWidget *widget)
{
	for (QWidget *cur = widget; cur; cur = cur->parentWidget()) {
		if (auto *dockWidget = qobject_cast<QDockWidget *>(cur))
			return dockWidget;
	}
	return nullptr;
}

static QDockWidget *active_dock_wrapper()
{
	return dockWrapper ? dockWrapper.data() : find_dock_wrapper(dock);
}

static bool is_docked_visible_on_right(QDockWidget *wrapper)
{
	if (!wrapper || !mainWindow)
		return false;
	if (wrapper->isFloating() || !wrapper->isVisible())
		return false;
	return mainWindow->dockWidgetArea(wrapper) == Qt::RightDockWidgetArea;
}

// Startup only: recover a closed/undocked dock onto the right. Skip
// addDockWidget when already visible there to avoid flicker and tab reshuffles.
// Default width is applied once; later width changes stick. The persisted flag
// is still named initial_dock_float_shown for compatibility.
static void ensure_virtual_recorder_visible_on_right()
{
	if (!dockWrapper || !mainWindow)
		return;

	if (!is_docked_visible_on_right(dockWrapper)) {
		dockWrapper->setFloating(false);
		mainWindow->addDockWidget(Qt::RightDockWidgetArea, dockWrapper);
	}

	if (sceneMgr && !sceneMgr->isInitialDockPlacementShown()) {
		mainWindow->resizeDocks(QList<QDockWidget *>{dockWrapper},
					QList<int>{DOCK_DEFAULT_WIDTH},
					Qt::Horizontal);
		sceneMgr->setInitialDockPlacementShown(true);
		blog(LOG_INFO,
		     "[VirtuEdit] Docked Virtual Recorder on the right (default width %d)",
		     DOCK_DEFAULT_WIDTH);
	}

	dockWrapper->show();
	dockWrapper->raise();
}

// Session recovery (Tools / scene collection): show without moving the dock.
static void show_virtual_recorder_dock()
{
	QDockWidget *wrapper = active_dock_wrapper();
	if (!wrapper)
		return;

	if (QAction *toggle = wrapper->toggleViewAction())
		toggle->setChecked(true);
	wrapper->setVisible(true);
	wrapper->show();
	wrapper->raise();
}

static void raise_virtual_recorder_dock()
{
	if (!dock)
		return;

	if (mainWindow) {
		mainWindow->show();
		mainWindow->raise();
		mainWindow->activateWindow();
	}

	show_virtual_recorder_dock();

	dock->show();
	dock->raise();
	dock->setFocus(Qt::OtherFocusReason);
}

static void cancel_virtual_recorder_startup_raise()
{
	startupRaiseGeneration++;
}

static void schedule_virtual_recorder_startup_raise()
{
	const int generation = ++startupRaiseGeneration;
	const int delays[] = {0, 750, 2000, 3500};
	for (int delay : delays) {
		QTimer::singleShot(delay, [generation]() {
			if (generation != startupRaiseGeneration)
				return;
			ensure_virtual_recorder_visible_on_right();
			raise_virtual_recorder_dock();
		});
	}
}

static obs_source_t *find_player_controls(obs_scene_t *scene)
{
	const char *names[] = {
		BROWSER_SOURCE_NAME,
		PREVIOUS_BROWSER_SOURCE_NAME,
		OLDER_PREVIOUS_BROWSER_SOURCE_NAME_2,
		OLDER_PREVIOUS_BROWSER_SOURCE_NAME,
		OLDER_BROWSER_SOURCE_NAME_VR,
		LEGACY_BROWSER_SOURCE_NAME,
		OLDER_BROWSER_SOURCE_NAME,
		OLDEST_BROWSER_SOURCE_NAME,
	};
	for (const char *name : names) {
		if (obs_sceneitem_t *item = obs_scene_find_source(scene, name))
			return obs_sceneitem_get_source(item);
	}
	return nullptr;
}

// The config remembers one scene. In another scene collection, use the current
// scene if it was set up before.
static bool select_current_scene_if_set_up()
{
	obs_source_t *current = obs_frontend_get_current_scene();
	obs_scene_t *scene = obs_scene_from_source(current);
	const bool setUp = scene && find_player_controls(scene);
	obs_source_release(current);
	return setUp && sceneMgr->selectReactionScene("");
}

static void restore_session()
{
	if (!sceneMgr || !ytController || !dock || obsClosing)
		return;

	const bool switched = collectionSwitched;
	if (switched) {
		// A recording stopped by the switch still needs its video details.
		if (dock->isSavingRecording()) {
			QTimer::singleShot(200, dock, restore_session);
			return;
		}
		collectionSwitched = false;
		dock->onSceneCollectionSwitched();
	}

	sceneMgr->restorePendingAudioTracks();
	if (sceneMgr->isSetupDone())
		return;
	if (!sceneMgr->restoreFromConfig() &&
	    !(switched && select_current_scene_if_set_up()))
		return;

	blog(LOG_INFO, "[VirtuEdit] Previous session restored");
	if (!ytController->getBrowserSource()) {
		if (obs_source_t *restored = sceneMgr->getBrowserSource())
			ytController->setBrowserSourceFromScene(restored);
	}
	if (!ytController->getBrowserSource()) {
		if (obs_source_t *found =
			    find_player_controls(sceneMgr->getScene()))
			ytController->setBrowserSourceFromScene(found);
	}
	dock->onSessionRestored();
}

static void on_frontend_event(enum obs_frontend_event event, void *data)
{
	(void)data;

	// Do not pick up scenes again after letting go of them.
	if (obsClosing && (event == OBS_FRONTEND_EVENT_SCENE_CHANGED ||
			   event == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP ||
			   event == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED))
		return;

	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		finishedLoading = true;
		schedule_virtual_recorder_startup_raise();
		[[fallthrough]];
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		show_virtual_recorder_dock();
		restore_session();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
		// Sent before OBS saves the old collection.
		if (dock)
			dock->onSceneCollectionClosing();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
		// OBS quits if a plugin still holds a source after this.
		if (!finishedLoading)
			break;
		collectionSwitched = true;
		if (dock)
			dock->onSceneCollectionClosing();
		if (ytController)
			ytController->destroyBrowserSource();
		if (sceneMgr)
			sceneMgr->releaseSources();
		break;
	case OBS_FRONTEND_EVENT_SCENE_CHANGED:
		// A new collection sends this before restore_session() runs.
		if (dock && !collectionSwitched)
			dock->onFrontendSceneChanged();
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STOPPED: {
		char *path = obs_frontend_get_last_recording();
		if (path) {
			blog(LOG_INFO,
			     "[VirtuEdit] Recording saved: %s", path);
			if (dock)
				dock->onCompositeRecordingReady(path);
			bfree(path);
		} else {
			blog(LOG_WARNING,
			     "[VirtuEdit] Recording stopped but OBS did not report a path");
			if (dock)
				dock->onCompositeRecordingReady("");
		}
		break;
	}
	case OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN:
		// The last event before OBS clears its scenes.
		obsClosing = true;
		cancel_virtual_recorder_startup_raise();
		if (dock)
			dock->onObsClosing();
		if (ytController)
			ytController->shutdown();
		if (sceneMgr)
			sceneMgr->releaseSources();
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STARTED:
		if (dock)
			dock->onCompositeRecordingStarted();
		break;
	default:
		break;
	}
}

bool obs_module_load(void)
{
	ytController = new YouTubeController();
	if (!ytController->init()) {
		blog(LOG_ERROR,
		     "[VirtuEdit] Failed to initialize WebSocket server");
		delete ytController;
		ytController = nullptr;
		return false;
	}

	sceneMgr = new SceneManager();

	obs_frontend_push_ui_translation(obs_module_get_string);

	mainWindow = (QMainWindow *)obs_frontend_get_main_window();

	dock = new VirtuEditDock(mainWindow, ytController, sceneMgr);
	dockWrapper = new QDockWidget(
		QString::fromUtf8(obs_module_text("VirtuEditDock")), mainWindow);
	dockWrapper->setObjectName(QStringLiteral("virtuedit_dock"));
	dockWrapper->setWidget(dock);
	dockWrapper->setAllowedAreas(Qt::LeftDockWidgetArea |
				     Qt::RightDockWidgetArea);
	dockWrapper->setMinimumWidth(DOCK_MIN_WIDTH);
	if (!obs_frontend_add_custom_qdock("virtuedit_dock", dockWrapper)) {
		blog(LOG_WARNING,
		     "[VirtuEdit] Failed to add custom dock; falling back to standard dock");
		dockWrapper->setWidget(nullptr);
		dockWrapper->deleteLater();
		dockWrapper = nullptr;
		obs_frontend_add_dock_by_id("virtuedit_dock",
					     obs_module_text("VirtuEditDock"),
					     dock);
	}

	toolsMenuAction = reinterpret_cast<QAction *>(
		obs_frontend_add_tools_menu_qaction(
			obs_module_text("OpenVirtuEditDock")));
	if (toolsMenuAction)
		QObject::connect(toolsMenuAction, &QAction::triggered,
				 []() { raise_virtual_recorder_dock(); });

	schedule_virtual_recorder_startup_raise();

	obs_frontend_pop_ui_translation();

	obs_frontend_add_event_callback(on_frontend_event, nullptr);

	blog(LOG_INFO, "[VirtuEdit] Plugin loaded (v%s, ws port %d)", VIRTUEDIT_VERSION,
	     ytController->getWsPort());
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(on_frontend_event, nullptr);
	cancel_virtual_recorder_startup_raise();

	// Stop background WebSocket delivery before destroying the dock callbacks.
	if (ytController)
		ytController->shutdown();

	if (dock) {
		obs_frontend_remove_dock("virtuedit_dock");
		delete dockWrapper;
	}
	delete toolsMenuAction;
	if (ytController) {
		delete ytController;
		ytController = nullptr;
	}
	if (sceneMgr) {
		delete sceneMgr;
		sceneMgr = nullptr;
	}
	blog(LOG_INFO, "[VirtuEdit] Plugin unloaded");
}
