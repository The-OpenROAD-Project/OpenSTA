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

#include <deque>
#include <istream>
#include <string>
#include <string_view>

#include "LibertyParse.hh"

#ifndef __FLEX_LEXER_H
#undef yyFlexLexer
#define yyFlexLexer LibertyFlexLexer
#include <FlexLexer.h>
#endif

namespace sta {

class Report;

class LibertyScanner : public LibertyFlexLexer
{
public:
  LibertyScanner(std::istream *stream,
                 std::string_view filename,
                 Report *report);
  ~LibertyScanner() override;
  virtual int lex(LibertyParse::semantic_type *yylval,
                  LibertyParse::location_type *yylloc);
  // YY_DECL defined in LibertyLex.ll
  // Method body created by flex in LibertyLex.cc

  std::string *filenamePtr() const { return filename_ptr_; }

  // Get rid of override virtual function warning.
  using FlexLexer::yylex;

private:
  std::string *internFilename(std::string_view filename);
  bool includeBegin(LibertyParse::location_type *loc);
  void fileEnd(LibertyParse::location_type *loc);
  void error(const char *msg);

  std::istream *stream_;
  std::string filename_;
  Report *report_;
  std::string token_;
  std::deque<std::string> filenames_;
  std::string *filename_ptr_;

  // Previous lex state for include files.
  std::string filename_prev_;
  std::istream *stream_prev_{nullptr};
  LibertyParse::location_type loc_prev_;
  int lineno_prev_{1};
};

} // namespace sta
