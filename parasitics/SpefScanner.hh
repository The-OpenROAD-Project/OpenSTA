// OpenSTA, Static Timing Analyzer
// Copyright (c) 2026, Parallax Software, Inc.
// 
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
// 
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
// 
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
// 
// The origin of this software must not be misrepresented; you must not
// claim that you wrote the original software.
// 
// Altered source versions must be plainly marked as such, and must not be
// misrepresented as being the original software.
// 
// This notice may not be removed or altered from any source distribution.

#pragma once

#include <string>
#include <string_view>

#include "SpefLocation.hh"
#include "SpefParse.hh"

#ifndef __FLEX_LEXER_H
#undef yyFlexLexer
#define yyFlexLexer SpefFlexLexer
#include <FlexLexer.h>
#endif

namespace sta {

class Report;

class SpefScanner : public SpefFlexLexer
{
public:
  SpefScanner(std::istream *stream,
              std::string_view filename,
              bool nets_only,
              SpefReader *reader,
              Report *report);
  virtual int lex(SpefParse::semantic_type *yylval,
                  SpefParse::location_type *yylloc);
  // YY_DECL defined in SpefLex.ll
  // Method body created by flex in SpefLex.cc

  void error(std::string_view msg);
  int line() const {  return yylineno; }
  // Stop before the second net and save its offset in prefixEnd().
  void stopAtSecondNet();
  size_t prefixEnd() const { return prefix_end_; }

  // Get rid of override virtual function warning.
  using FlexLexer::yylex;

private:
  // Return true at the second net when stopAtSecondNet() was called.
  bool atPrefixEnd();

  std::string_view filename_;
  bool nets_only_;
  SpefReader *reader_;
  Report *report_;
  std::string token_;
  bool stop_at_second_net_{false};
  bool net_seen_{false};
  size_t consumed_{0};
  size_t prefix_end_{std::string::npos};
};

} // namespace sta
