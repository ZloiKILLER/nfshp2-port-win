#include "app/test/parts.h"
#include "core/testing.h"

int main()
{
    test_time_and_hands();
    test_road();
    test_rules();
    test_places();
    test_words();
    test_screen();
    test_world();
    test_sounds();
    return core::testing::failures("app");
}
