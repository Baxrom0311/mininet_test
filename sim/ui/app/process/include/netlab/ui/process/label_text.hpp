// A document string on its way to a LABEL, and never to an editing field.
//
// NOTHING IN THE MODEL FORMAT BOUNDS THE LENGTH OF A STRING. `model::check_text` asks only that a
// `String` value is valid UTF-8 - the 256-byte limit is `check_name`, which applies to `Enum`
// values and to the format's own names, not to the strings inside a process model's state table.
// So a transition's condition, a state's name, an executive and a transition's name may each be
// megabytes long, and a state table with a 2 MB condition in it is a 2 MB file that `netlab pack`
// accepts and this editor must open.
//
// Every place this editor turns one of those strings into something to LOOK at - a word drawn
// beside a curve, a row of the evaluation-order list, the note under the condition field, a
// sentence in the status line - already shows at most a few hundred pixels of it. Handing Qt the
// whole string there buys nothing and costs a text layout of the whole string, per label, PER
// REPAINT: one 2 MB condition cost 423 ms a frame in the development build and 14 ms optimised
// before this existed, which is a diagram that cannot be scrolled. `sim/docs/ui-process.md`
// section 8.6 has the figures.
//
// This is NOT used for `CodeEdit` or for the state's name field. Those two are what the user
// edits, their contents are compared against the document to decide whether an edit happened, and
// a truncated value loaded into them would be committed back as the truncation - which would turn
// a cost defect into data loss.
#pragma once

#include <QString>
#include <cstddef>
#include <string>

namespace netlab::ui::proc {

// How much of a document string a label is given. Three hundred bytes is far more than any of
// these labels can show and far less than enough to be worth laying out.
inline constexpr std::size_t kMaxLabelBytes = 300;

// The string, cut at a UTF-8 character boundary and marked as cut. Short strings - every one in
// every machine in this tree - come through untouched.
QString label_of(const std::string& s);

}  // namespace netlab::ui::proc
