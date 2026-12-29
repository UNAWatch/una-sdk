#ifndef MAINPRESENTER_HPP
#define MAINPRESENTER_HPP

#include <gui/model/ModelListener.hpp>
#include <mvp/Presenter.hpp>

using namespace touchgfx;

class MainView;

class MainPresenter : public touchgfx::Presenter, public ModelListener
{
public:
    MainPresenter(MainView& v);

    /**
     * The activate function is called automatically when this screen is "switched in"
     * (ie. made active). Initialization logic can be placed here.
     */
    virtual void activate();

    /**
     * The deactivate function is called automatically when this screen is "switched out"
     * (ie. made inactive). Teardown functionality can be placed here.
     */
    virtual void deactivate();

    virtual ~MainPresenter() {}

    virtual void onIdleTimeout() override;
    virtual void onGpsFix(bool acquired) override;
    virtual void onAccessoryStatus(uint8_t state, const char* name) override;  // WP-S4

    /// False if the start could not be sent (see Model::trackStart()).
    bool startTrack();
    void setPendingIntervalsMode(bool mode);
    IdleScreen idleScreen() override;
    void showReminder(uint8_t seconds) override;
    bool consumeReminderKey(uint8_t key) { return model->consumeReminderKey(key); }
    void exitApp();

    /// Offer today's scheduled workout, once, when the list arrives.
    void checkTodayPrompt();

    virtual void onWorkoutList() override;

private:
    MainPresenter();

    MainView& view;
};

#endif // MAINPRESENTER_HPP
