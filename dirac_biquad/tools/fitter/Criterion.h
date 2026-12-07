// The ISO 226 row factors and the population spread the fitter ranks on.
#ifndef DIRACFIT_CRITERION_H
#define DIRACFIT_CRITERION_H

#include <string>
#include <string_view>
#include <vector>

#include "Result.h"

namespace diracfit {

class Criterion {
public:
    static constexpr const char* kFormula = "iso226_weighted_error_population_std_v1";
    static constexpr const char* kStatisticKey = "weighted_sigma";

    static Criterion from_cli(int argc, char** argv);
    static bool retired(std::string_view name);

    const char* kind() const { return "iso226"; }
    double phon() const;

    Criterion with_weights(const std::vector<double>& frequencies) const;
    std::vector<double> factors(const std::vector<double>& frequencies) const;
    double factor(double frequency) const;

    // Factors are attached when the caller has its grid.
    const std::vector<double>& weights() const { return weights_; }
    bool weighted() const { return !weights_.empty(); }

    double of(const PayloadScore& s) const { return s.weighted_sigma; }
    double of(const Score& s) const { return s.weighted_sigma; }

    std::string describe() const;

private:
    std::vector<double> weights_;
};

}  // namespace diracfit

#endif  // DIRACFIT_CRITERION_H
