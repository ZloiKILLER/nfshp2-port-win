#include <cstdio>
#include <string>
#include <vector>

#include "app/lists.h"
#include "app/options.h"
#include "app/selftest.h"
#include "app/shot.h"
#include "app/viewer.h"

int main(int argc, char **argv)
{
    using Action = app::Options::Action;
    const app::Options options = app::read_options(std::vector<std::string>(argv + 1, argv + argc));
    switch (options.action) {
    case Action::run: return app::run_viewer();
    case Action::shot: return app::run_shot(options.shot);
    case Action::selftest: return app::run_selftest(options.everything);
    case Action::list: return app::show_list();
    case Action::version: return app::show_version();
    case Action::help: std::fputs(app::help_text().c_str(), stdout); return 0;
    case Action::bad: std::fprintf(stderr, "%s\n%s", options.complaint.c_str(), app::help_text().c_str()); return 2;
    }
    return 2;
}
