#include <gui/main_screen/MainView.hpp>
#include <gui/main_screen/MainPresenter.hpp>

MainPresenter::MainPresenter(MainView& v)
    : view(v)
{

}

void MainPresenter::activate()
{
    view.setPositionId(model->menu().get());
    model->menu().resetChildren();
    model->resetIdleTimer();

    view.setGpsFix(model->hasGpsFix());
    view.setAccessoryStatus(model->getAccessoryState(), "");
}

void MainPresenter::deactivate()
{
    model->menu().set(view.getPositionId());
}

MainPresenter::IdleScreen MainPresenter::idleScreen()
{
    return view.getPositionId() == App::MenuNav::Root::ID_START ? IdleScreen::Start : IdleScreen::Other;
}

void MainPresenter::showReminder(uint8_t seconds)
{
    view.showReminder(seconds);
}

void MainPresenter::onIdleTimeout()
{
    if (view.getPositionId() != App::MenuNav::Root::ID_START) {
        model->exitApp();
    }
}

void MainPresenter::onGpsFix(bool acquired)
{
    view.setGpsFix(acquired);
}

void MainPresenter::onAccessoryStatus(uint8_t state, const char* name)
{
    view.setAccessoryStatus(state, name);
}

bool MainPresenter::startTrack()
{
    return model->trackStart();
}

void MainPresenter::exitApp()
{
    model->exitApp();
}
