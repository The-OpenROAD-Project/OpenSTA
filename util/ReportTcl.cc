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

#include "ReportTcl.hh"

#include <cstdio>
#include <cstdlib>

namespace sta {

using ::ClientData;
using ::Tcl_Channel;
using ::Tcl_ChannelOutputProc;
using ::Tcl_ChannelType;
using ::Tcl_DriverOutputProc;
using ::Tcl_GetChannelInstanceData;
using ::Tcl_GetChannelType;

extern "C" {

#if TCL_MAJOR_VERSION >= 9
#define CONST84 const
#endif

static int
encapOutputProc(ClientData instanceData,
                CONST84 char *buf,
                int toWrite,
                int *errorCodePtr);
static int
encapSetOptionProc(ClientData instanceData,
                   Tcl_Interp *interp,
                   CONST84 char *optionName,
                   CONST84 char *value);
static int
encapGetOptionProc(ClientData instanceData,
                   Tcl_Interp *interp,
                   CONST84 char *optionName,
                   Tcl_DString *dsPtr);
static int
encapInputProc(ClientData instanceData,
               char *buf,
               int bufSize,
               int *errorCodePtr);
static void
encapWatchProc(ClientData instanceData, int mask);
static int
encapGetHandleProc(ClientData instanceData,
                   int direction,
                   ClientData *handlePtr);
static int
encapBlockModeProc(ClientData instanceData, int mode);

static int
encapClose2Proc(ClientData instanceData,
                Tcl_Interp *interp,
                int flags);

#if TCL_MAJOR_VERSION < 9
static int
encapCloseProc(ClientData instanceData, Tcl_Interp *interp);
static int
encapSeekProc(ClientData instanceData,
              // NOLINTNEXTLINE(google-runtime-int)  // Tcl_DriverSeekProc offset
              long offset,
              int seekMode,
              int *errorCodePtr);
#endif

}  // extern "C"

Tcl_ChannelType tcl_encap_type_stdout = {
  .typeName = "file",
  .version = TCL_CHANNEL_VERSION_5,
#if TCL_MAJOR_VERSION < 9
  .closeProc = encapCloseProc,
#else
  .closeProc = nullptr,  // closeProc unused
#endif
  .inputProc = encapInputProc,
  .outputProc = encapOutputProc,
#if TCL_MAJOR_VERSION < 9
  .seekProc = encapSeekProc,
#else
  .seekProc = nullptr,  // seekProc unused
#endif
  .setOptionProc = encapSetOptionProc,
  .getOptionProc = encapGetOptionProc,
  .watchProc = encapWatchProc,
  .getHandleProc = encapGetHandleProc,
  .close2Proc = encapClose2Proc,
  .blockModeProc = encapBlockModeProc,
  .flushProc = nullptr,
  .handlerProc = nullptr,
  .wideSeekProc = nullptr,
  .threadActionProc = nullptr,
  .truncateProc = nullptr,
};

////////////////////////////////////////////////////////////////

ReportTcl::ReportTcl() = default;

ReportTcl::~ReportTcl()
{
  tcl_encap_stdout_ = nullptr;
  tcl_encap_stderr_ = nullptr;
  if (tcl_stdout_)
    Tcl_UnstackChannel(interp_, tcl_stdout_);
  if (tcl_stderr_)
    Tcl_UnstackChannel(interp_, tcl_stderr_);
}

void
ReportTcl::setTclInterp(Tcl_Interp *interp)
{
  interp_ = interp;
  tcl_stdout_ = Tcl_GetStdChannel(TCL_STDOUT);
  tcl_stderr_ = Tcl_GetStdChannel(TCL_STDERR);
  // Tcl_GetStdChannel returns null when the process has no such channel.
  if (tcl_stdout_)
    tcl_encap_stdout_ = Tcl_StackChannel(interp,
                                         &tcl_encap_type_stdout,
                                         this,
                                         TCL_WRITABLE,
                                         tcl_stdout_);
  if (tcl_stderr_)
    tcl_encap_stderr_ = Tcl_StackChannel(interp,
                                         &tcl_encap_type_stdout,
                                         this,
                                         TCL_WRITABLE,
                                         tcl_stderr_);
}

size_t
ReportTcl::printConsole(const char *buffer,
                        size_t length)
{
  if (tcl_stdout_)
    return printTcl(tcl_stdout_, buffer, length);
  else
    return Report::printConsole(buffer, length);
}

size_t
ReportTcl::printTcl(Tcl_Channel channel,
                    const char *buffer,
                    size_t length)
{
  const Tcl_ChannelType *ch_type = Tcl_GetChannelType(channel);
  Tcl_DriverOutputProc *output_proc = Tcl_ChannelOutputProc(ch_type);
  ClientData clientData = Tcl_GetChannelInstanceData(channel);
  int error_code;

  Tcl_DString enc_name;
  Tcl_DStringInit(&enc_name);
  if (Tcl_GetChannelOption(nullptr, channel, "-encoding", &enc_name) != TCL_OK) {
    Tcl_DStringFree(&enc_name);
    return output_proc(clientData, const_cast<char *>(buffer),
                       static_cast<int>(length), &error_code);
  }
  Tcl_Encoding encoding = Tcl_GetEncoding(interp_, Tcl_DStringValue(&enc_name));
  Tcl_DStringFree(&enc_name);

  if (encoding == nullptr)
    return output_proc(clientData, const_cast<char *>(buffer),
                       static_cast<int>(length), &error_code);

  Tcl_DString encoded;
  Tcl_DStringInit(&encoded);
  Tcl_UtfToExternalDString(encoding, buffer, static_cast<int>(length), &encoded);
  Tcl_FreeEncoding(encoding);

  const int encoded_len = Tcl_DStringLength(&encoded);
  int written = 0;
  while (written < encoded_len) {
    const int count = output_proc(clientData,
                                  Tcl_DStringValue(&encoded) + written,
                                  encoded_len - written,
                                  &error_code);
    if (count <= 0) {
      Tcl_DStringFree(&encoded);
      return count;
    }
    written += count;
  }

  Tcl_DStringFree(&encoded);
  return length;
}

void
ReportTcl::flush()
{
  if (tcl_encap_stdout_)
    Tcl_Flush(tcl_encap_stdout_);
  if (tcl_encap_stderr_)
    Tcl_Flush(tcl_encap_stderr_);
}

// Tcl_Main can eval multiple commands before the flushing the command
// output, so the log/redirect commands must force a flush.
void
ReportTcl::logBegin(std::string_view filename)
{
  flush();
  Report::logBegin(filename);
}

void
ReportTcl::logEnd()
{
  flush();
  Report::logEnd();
}

void
ReportTcl::redirectFileBegin(std::string_view filename)
{
  flush();
  Report::redirectFileBegin(filename);
}

void
ReportTcl::redirectFileAppendBegin(std::string_view filename)
{
  flush();
  Report::redirectFileAppendBegin(filename);
}

void
ReportTcl::redirectFileEnd()
{
  flush();
  Report::redirectFileEnd();
}

void
ReportTcl::redirectStringBegin()
{
  flush();
  Report::redirectStringBegin();
}

const char *
ReportTcl::redirectStringEnd()
{
  flush();
  return Report::redirectStringEnd();
}

////////////////////////////////////////////////////////////////

static int
encapOutputProc(ClientData instanceData,
                CONST84 char *buf,
                int toWrite,
                int *)
{
  ReportTcl *report = reinterpret_cast<ReportTcl *>(instanceData);
  return report->printString(buf, toWrite);
}

static int
encapInputProc(ClientData,
               char *,
               int,
               int *)
{
  return -1;
}

static int
encapSetOptionProc(ClientData,
                   Tcl_Interp *,
                   CONST84 char *,
                   CONST84 char *)
{
  return 0;
}

static int
encapGetOptionProc(ClientData,
                   Tcl_Interp *,
                   CONST84 char *,
                   Tcl_DString *)
{
  return 0;
}

static void
encapWatchProc(ClientData, int)
{
}

static int
encapGetHandleProc(ClientData,
                   int,
                   ClientData *)
{
  return TCL_ERROR;
}

static int
encapBlockModeProc(ClientData,
                   int)
{
  return 0;
}

// Close channel implementing CloseProc() or Close2Proc()
static int
closeChannel(ReportTcl *report)
{
  report->logEnd();
  report->redirectFileEnd();
  report->redirectStringEnd();
  return 0;
}

static int
encapClose2Proc(ClientData instanceData,
                Tcl_Interp *,
                int)
{
  return closeChannel(reinterpret_cast<ReportTcl *>(instanceData));
}

#if TCL_MAJOR_VERSION < 9

static int
encapCloseProc(ClientData instanceData,
               Tcl_Interp *)
{
  return closeChannel(reinterpret_cast<ReportTcl *>(instanceData));
}

static int
encapSeekProc(ClientData,
              // NOLINTNEXTLINE(google-runtime-int)  // Tcl_DriverSeekProc offset
              long,
              int,
              int *)
{
  return -1;
}

#endif

}  // namespace sta
