// The green final program of an AZRI run (final_program.hpp).

#include "final_program.hpp"

#include <algorithm>
#include <optional>

#include "files.hpp"
#include "process.hpp"
#include "program.hpp"

namespace azri::ai {

std::string final_program_name(std::string_view key) {
    std::string name(key);
    std::replace(name.begin(), name.end(), '/', '_');
    return name + ".azr";
}

void save_final_program(const RunSettings& settings, const Planned& planned, ProgramForm form,
                        const std::filesystem::path& workspace, const RunRecord& record) {
    if (!is_azri_arm(planned.arm) || form != ProgramForm::one_file || record.status != "ok" ||
        !run_totals(record).green) {
        return;
    }
    const std::optional<ProgramFiles> files = read_session_program(workspace, Lang::azri, form);
    const std::string entry(source_name(Lang::azri));
    if (!files || !files->contains(entry)) {
        return;
    }
    (void)write_file(settings.transcripts / utf8_path(final_program_name(planned.key)),
                     files->at(entry));
}

}  // namespace azri::ai
