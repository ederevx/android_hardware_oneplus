#include "Criterion.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <string>

#include "Iso226.h"

namespace diracfit {

namespace {

// The spellings this criterion retired, each refused by name so a stored campaign recipe fails
// with its migration instead of reading as a typo.
constexpr std::string_view kRetired[] = {
    "--weighting",        "--unweighted",       "--phon",
    "--first-term",       "--percentile-weight", "--peak-weight",
    "--variance-weight",  "--spread-weight",    "--reference-sigma",
    "--reference-peak",
};

}  // namespace

bool Criterion::retired(std::string_view name) {
    return std::find(std::begin(kRetired), std::end(kRetired), name) != std::end(kRetired);
}

Criterion Criterion::from_cli(int argc, char** argv) {
    for (int i = 1; i < argc;) {
        const std::string_view option(argv[i]);
        if (retired(option))
            throw std::runtime_error(std::string(option) + " is retired: the criterion is fixed");
        // The fit's standalone switches have no operand. All active scorer options take one.
        i += option == "--list-routes" || option == "--threads" ? 1 : 2;
    }
    return {};
}

double Criterion::phon() const {
    return Iso226::kDefaultPhon;
}

Criterion Criterion::with_weights(const std::vector<double>& frequencies) const {
    Criterion c;
    c.weights_ = factors(frequencies);
    return c;
}

std::vector<double> Criterion::factors(const std::vector<double>& frequencies) const {
    return Iso226::weights(frequencies, phon());
}

double Criterion::factor(double frequency) const {
    return Iso226::sensitivity(frequency, phon());
}

std::string Criterion::describe() const {
    return std::string(kind()) + "@" + std::to_string(phon()) + " phon weighted sigma";
}

}  // namespace diracfit
