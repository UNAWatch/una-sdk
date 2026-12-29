#ifndef SDK_GUI_ACTIVITY_REMINDER_HPP
#define SDK_GUI_ACTIVITY_REMINDER_HPP

#include <touchgfx/Color.hpp>
#include <touchgfx/containers/Container.hpp>
#include <touchgfx/widgets/Box.hpp>
#include <touchgfx/widgets/TextAreaWithWildcard.hpp>
#include <texts/TextKeysAndLanguages.hpp>

namespace SDK::GUI
{

class ActivityReminder : public touchgfx::Container
{
public:
    ActivityReminder()
    {
        setPosition(0, 0, 240, 240);
        mBackground.setPosition(0, 0, 240, 240);
        mBackground.setColor(0);
        add(mBackground);
        touchgfx::Unicode::snprintf(mTitle, 16, "Exiting in");
        touchgfx::Unicode::snprintf(mHint, 20, "Any button to stay");
        line(mHeading, mTitle, 43, T_TMP_MEDIUM_18);
        line(mNumber, mDigits, 72, T_TMP_SEMIBOLD_60);
        mNumber.setColor(touchgfx::Color::getColorFromRGB(255, 170, 0));
        line(mFooter, mHint, 162, T_TMP_MEDIUM_18);
        setVisible(false);
    }

    void show(uint8_t seconds)
    {
        touchgfx::Unicode::snprintf(mDigits, 3, "%d", seconds);
        setVisible(true);
        invalidate();
    }

private:
    using Text = touchgfx::TextAreaWithOneWildcard;
    void line(Text& text, touchgfx::Unicode::UnicodeChar* buffer, int y, TypedTextId font)
    {
        text.setTypedText(touchgfx::TypedText(font));
        text.setWildcard(buffer);
        text.setPosition(0, y, 240, 84);
        text.setColor(touchgfx::Color::getColorFromRGB(255, 255, 255));
        add(text);
    }

    touchgfx::Box mBackground;
    Text mHeading, mNumber, mFooter;
    touchgfx::Unicode::UnicodeChar mTitle[16]{}, mDigits[3]{}, mHint[20]{};
};

} // namespace SDK::GUI
#endif
