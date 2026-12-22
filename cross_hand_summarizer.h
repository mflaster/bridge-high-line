#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "card.h"
#include "hand.h"
#include "unknown_cards_invariant.h"

class ConditionalLine;

struct JointSuitBounds {
  int min_hand1 = 999;
  int max_hand1 = -1;
  int min_hand2 = 999;
  int max_hand2 = -1;
  int min_combined = 999;
  int max_combined = -1;
};

struct HonorPossessionStats {
  int hand1_count = 0;
  int hand2_count = 0;
  int both_count = 0;
  int neither_count = 0;
};

class DealBitset {
 public:
  static constexpr size_t kInlineWords = 4;

  DealBitset() = default;
  explicit DealBitset(size_t num_bits);

  size_t size() const { return num_bits_; }
  size_t num_words() const { return num_words_; }

  void Set(size_t bit_idx);
  bool Test(size_t bit_idx) const;
  int PopCount() const;
  bool Empty() const;

  DealBitset operator&(const DealBitset& other) const;
  DealBitset operator|(const DealBitset& other) const;
  int AndPopCount(const DealBitset& other) const;
  int OrPopCount(const DealBitset& other) const;
  int AndNotCount(const DealBitset& other) const;
  bool IsSubsetOf(const DealBitset& other) const { return AndNotCount(other) == 0; }

  bool operator==(const DealBitset& other) const;
  bool operator!=(const DealBitset& other) const { return !(*this == other); }
  bool operator<(const DealBitset& other) const;
  uint64_t Hash(uint64_t seed = 0x9e3779b97f4a7c15ULL) const noexcept;

  const uint64_t* words() const {
    return num_words_ <= kInlineWords ? inline_words_ : heap_words_.data();
  }
  uint64_t* mutable_words() {
    return num_words_ <= kInlineWords ? inline_words_ : heap_words_.data();
  }

 private:
  size_t num_bits_ = 0;
  size_t num_words_ = 0;
  uint64_t inline_words_[kInlineWords] = {0};
  std::vector<uint64_t> heap_words_;
};

enum class AtomicPredicateFamily {
  kHonorPossession,
  kSuitHonorVariable,
  kExactSuitLength,
  kSuitLengthRange,
  kMaxSuitLength,
  kShortestLength,
  kCrossSuitCard,
  kCrossSuitLength,
};

struct AtomicPredicateEntry {
  std::shared_ptr<UnknownCardsInvariant> invariant;
  std::shared_ptr<UnknownCardsInvariant> composite_invariant;
  AtomicPredicateFamily family = AtomicPredicateFamily::kHonorPossession;
  Suit honor_suit = Suit::SPADES;
  HonorPossessionTargetHand honor_target = HonorPossessionTargetHand::kHand1;
  uint8_t pure_suit_mask = 0;
  uint8_t hand_suit_mask = 0;
  std::string rule;
  DealBitset target_bits;
  DealBitset opposing_bits;
  DealBitset eval_bits;
  int target_count = 0;
  int opposing_count = 0;
};

class AtomicPredicateCatalog {
 public:
  AtomicPredicateCatalog(
      const std::vector<PairedDeal>& target_deals,
      const std::vector<PairedDeal>* opposing_deals = nullptr,
      const HandLabelFormatter& formatter = HandLabelFormatter(),
      const std::vector<PairedDeal>* eval_bifurcations = nullptr);

  int target_size() const { return target_size_; }
  int opposing_size() const { return opposing_size_; }
  uint64_t unknown_cards() const { return unknown_cards_; }
  int cards_per_hand() const { return cards_per_hand_; }
  const HandLabelFormatter& formatter() const { return formatter_; }

  const std::vector<AtomicPredicateEntry>& entries() const { return entries_; }
  std::vector<AtomicPredicateEntry> DeduplicatedEntries() const;

 private:
  int target_size_ = 0;
  int opposing_size_ = 0;
  uint64_t unknown_cards_ = 0;
  int cards_per_hand_ = 0;
  HandLabelFormatter formatter_;
  std::vector<AtomicPredicateEntry> entries_;
};

struct SynthesizedCandidate {
  std::shared_ptr<UnknownCardsInvariant> invariant;
  std::string rule;
  DealBitset target_bits;
  DealBitset opposing_bits;
  DealBitset eval_bits;
  int target_count = 0;
  int opposing_count = 0;
  int clause_count = 1;
};

class SetCoverSynthesizer {
 public:
  static constexpr size_t kBeamWidth = 32;
  static constexpr int kMaxClauses = 3;

  static bool PassesUniformRecallOrContrastGate(int target_count,
                                                int target_total,
                                                int opposing_count,
                                                int opposing_total);

  static std::vector<SynthesizedCandidate> Synthesize(
      const AtomicPredicateCatalog& catalog);
};

class JointSuitRuleExtractor {
 public:
  explicit JointSuitRuleExtractor(HandLabelFormatter formatter)
      : formatter_(std::move(formatter)) {}

  JointSuitRuleExtractor(std::string hand1_label = "hand 1",
                         std::string hand2_label = "hand 2",
                         HandLabelMode mode = HandLabelMode::kVerbatim)
      : formatter_(std::move(hand1_label), std::move(hand2_label), mode) {}

  void ProcessDeal(const PairedDeal& deal);
  const std::map<Suit, JointSuitBounds>& GetSuitBounds() const {
    return suit_bounds_;
  }
  std::vector<std::shared_ptr<UnknownCardsInvariant>> ExtractInvariants() const;
  std::vector<std::string> ExtractRules() const;

 private:
  HandLabelFormatter formatter_;
  std::map<Suit, JointSuitBounds> suit_bounds_;
  std::map<Suit, std::map<int, int>> shortest_counts_;
  int total_deals_ = 0;
  std::vector<PairedDeal> deals_;
};

class HonorPossessionClassifier {
 public:
  explicit HonorPossessionClassifier(HandLabelFormatter formatter)
      : formatter_(std::move(formatter)) {}

  HonorPossessionClassifier(std::string hand1_label = "hand 1",
                            std::string hand2_label = "hand 2",
                            HandLabelMode mode = HandLabelMode::kVerbatim)
      : formatter_(std::move(hand1_label), std::move(hand2_label), mode) {}

  void ProcessDeal(const PairedDeal& deal);
  const std::map<Suit, std::map<int, HonorPossessionStats>>& GetHonorStats()
      const {
    return honor_stats_;
  }
  const std::map<Suit, HonorPossessionStats>& GetSuitHonorStats() const {
    return suit_honor_stats_;
  }
  std::vector<std::shared_ptr<UnknownCardsInvariant>> ExtractInvariants() const;
  std::vector<std::string> ExtractRules() const;

 private:
  HandLabelFormatter formatter_;
  // Map of Suit -> (honor rank 8..12 -> HonorPossessionStats)
  std::map<Suit, std::map<int, HonorPossessionStats>> honor_stats_;
  // Map of Suit -> HonorPossessionStats for suit-level honor holding
  std::map<Suit, HonorPossessionStats> suit_honor_stats_;
  int total_deals_ = 0;
  std::vector<PairedDeal> deals_;
};

class CrossSuitConditionalRuleExtractor {
 public:
  CrossSuitConditionalRuleExtractor() = default;

  explicit CrossSuitConditionalRuleExtractor(
      const HandLabelFormatter& /*formatter*/) {}

  CrossSuitConditionalRuleExtractor(
      const std::string& /*hand1_label*/,
      const std::string& /*hand2_label*/ = "hand 2",
      HandLabelMode /*mode*/ = HandLabelMode::kVerbatim) {}

  void ProcessDeal(const PairedDeal& deal);
  std::vector<std::shared_ptr<UnknownCardsInvariant>> ExtractInvariants() const;
  std::vector<std::string> ExtractRules() const;

 private:
  int total_deals_ = 0;
  std::vector<PairedDeal> deals_;
};

struct InvariantStats {
  std::shared_ptr<UnknownCardsInvariant> invariant;
  std::string rule;
  int holds_count = 0;
  int total_bifurcations = 0;
  int success_when_holds_count = 0;
  bool has_line_stats = false;
  bool is_failure_mode = false;

  double holds_rate() const {
    return total_bifurcations > 0
               ? static_cast<double>(holds_count) / total_bifurcations
               : 0.0;
  }

  double success_when_holds_rate() const {
    return (has_line_stats && holds_count > 0)
               ? static_cast<double>(success_when_holds_count) / holds_count
               : 0.0;
  }

  int holds_percent() const;
  int success_when_holds_percent() const;
  std::string FormatRuleWithStats() const;
};

struct CrossHandSummaryReport {
  int total_deals = 0;
  uint64_t unknown_cards = 0;
  int cards_per_hand = 0;
  std::vector<std::string> invariant_rules;
  std::vector<InvariantStats> invariant_stats;
  std::map<Suit, JointSuitBounds> suit_bounds;
  std::map<Suit, std::map<int, HonorPossessionStats>> honor_stats;

  bool HasRule(const std::string& rule_str) const {
    for (const auto& r : invariant_rules) {
      if (r == rule_str || r.find(rule_str) != std::string::npos) {
        return true;
      }
    }
    return false;
  }

  std::string ToString() const;
};

bool EvaluateRuleOnDeal(const std::string& rule,
                        const PairedDeal& deal,
                        const std::string& hand1_label = "hand 1",
                        const std::string& hand2_label = "hand 2");

bool EvaluateRuleOnDeal(const std::string& rule,
                        const PairedDeal& deal,
                        const HandLabelFormatter& formatter);

std::vector<InvariantStats> EvaluateCandidateInvariants(
    std::vector<std::shared_ptr<UnknownCardsInvariant>> candidate_invariants,
    uint64_t unknown_cards,
    int hand1_size,
    const std::string& hand1_label = "hand 1",
    const std::string& hand2_label = "hand 2",
    int num_bifurcations = 200,
    const ConditionalLine* line = nullptr,
    bool is_failure_mode = false,
    uint64_t fixed_hand1 = 0,
    uint64_t fixed_hand2 = 0);

std::vector<InvariantStats> EvaluateCandidateInvariants(
    std::vector<std::shared_ptr<UnknownCardsInvariant>> candidate_invariants,
    uint64_t unknown_cards,
    int hand1_size,
    const HandLabelFormatter& formatter,
    int num_bifurcations = 200,
    const ConditionalLine* line = nullptr,
    bool is_failure_mode = false,
    uint64_t fixed_hand1 = 0,
    uint64_t fixed_hand2 = 0);

std::vector<std::shared_ptr<UnknownCardsInvariant>>
FilterUninterestingInvariants(
    std::vector<std::shared_ptr<UnknownCardsInvariant>> candidate_invariants,
    uint64_t unknown_cards,
    int hand1_size,
    const std::string& hand1_label = "hand 1",
    const std::string& hand2_label = "hand 2",
    int num_bifurcations = 200,
    const ConditionalLine* line = nullptr);

std::vector<std::shared_ptr<UnknownCardsInvariant>>
FilterUninterestingInvariants(
    std::vector<std::shared_ptr<UnknownCardsInvariant>> candidate_invariants,
    uint64_t unknown_cards,
    int hand1_size,
    const HandLabelFormatter& formatter,
    int num_bifurcations = 200,
    const ConditionalLine* line = nullptr);

std::vector<std::string> FilterUninterestingRules(
    const std::vector<std::string>& candidate_rules,
    uint64_t unknown_cards,
    int hand1_size,
    const std::string& hand1_label = "hand 1",
    const std::string& hand2_label = "hand 2",
    int num_bifurcations = 200,
    const ConditionalLine* line = nullptr);

std::vector<std::string> FilterUninterestingRules(
    const std::vector<std::string>& candidate_rules,
    uint64_t unknown_cards,
    int hand1_size,
    const HandLabelFormatter& formatter,
    int num_bifurcations = 200,
    const ConditionalLine* line = nullptr);

class CrossHandDealSetSummarizer {
 public:
  CrossHandDealSetSummarizer() = default;

  CrossHandSummaryReport Summarize(
      const std::vector<PairedDeal>& deals,
      const HandLabelFormatter& formatter,
      const ConditionalLine* line = nullptr,
      const std::vector<PairedDeal>* opposing_deals = nullptr,
      bool is_failure_mode = false,
      uint64_t fixed_hand1 = 0,
      uint64_t fixed_hand2 = 0) const;

  CrossHandSummaryReport Summarize(
      const std::vector<PairedDeal>& deals,
      const std::string& hand1_label = "hand 1",
      const std::string& hand2_label = "hand 2",
      const ConditionalLine* line = nullptr,
      const std::vector<PairedDeal>* opposing_deals = nullptr,
      bool is_failure_mode = false,
      uint64_t fixed_hand1 = 0,
      uint64_t fixed_hand2 = 0) const;
};
