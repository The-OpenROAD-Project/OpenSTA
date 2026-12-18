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
#include <mutex>
#include <thread>
#include <vector>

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

struct EncapChannelState
{
  std::mutex mutex;
  std::vector<ReportTcl *> reports;
  std::thread::id owner_thread;
  Tcl_Channel stdout_chan{nullptr};
  Tcl_Channel stderr_chan{nullptr};
  int channel_refs{0};
};

static EncapChannelState *
findChannelState(Tcl_Channel chan,
                 Tcl_Channel &base_chan,
                 Tcl_Channel &encap_chan)
{
  EncapChannelState *state = nullptr;
  if (chan) {
    Tcl_Channel top = Tcl_GetTopChannel(chan);
    if (Tcl_GetChannelType(top) == &tcl_encap_type_stdout) {
      base_chan = Tcl_GetStackedChannel(top);
      encap_chan = top;
      state = reinterpret_cast<EncapChannelState *>(
        Tcl_GetChannelInstanceData(top));
    }
    else {
      base_chan = chan;
      encap_chan = nullptr;
    }
  }
  else {
    base_chan = nullptr;
    encap_chan = nullptr;
  }
  return state;
}

ReportTcl::ReportTcl() = default;

ReportTcl::~ReportTcl()
{
  EncapChannelState *state = channel_state_;
  channel_state_ = nullptr;
  bool is_owner = false;
  if (state) {
    std::scoped_lock lock(state->mutex);
    is_owner = (std::this_thread::get_id() == state->owner_thread)
        && (state->channel_refs > 0);
  }
  if (is_owner)
    flush();
  tcl_encap_stdout_ = nullptr;
  tcl_encap_stderr_ = nullptr;
  Report::logEnd();
  Report::redirectFileEnd();
  if (state) {
    Tcl_Channel unstack_stdout = nullptr;
    Tcl_Channel unstack_stderr = nullptr;
    bool delete_state = false;
    {
      std::scoped_lock lock(state->mutex);
      std::erase(state->reports, this);
      if (state->reports.empty()) {
        if (state->channel_refs == 0)
          delete_state = true;
        else if (std::this_thread::get_id() == state->owner_thread) {
          unstack_stdout = state->stdout_chan;
          unstack_stderr = state->stderr_chan;
          state->stdout_chan = nullptr;
          state->stderr_chan = nullptr;
        }
      }
    }
    if (unstack_stdout)
      Tcl_UnstackChannel(nullptr, unstack_stdout);
    if (unstack_stderr)
      Tcl_UnstackChannel(nullptr, unstack_stderr);
    if (delete_state)
      delete state;
  }
}

void
ReportTcl::setTclInterp(Tcl_Interp *interp)
{
  interp_ = interp;
  Tcl_Channel std_out = Tcl_GetStdChannel(TCL_STDOUT);
  Tcl_Channel std_err = Tcl_GetStdChannel(TCL_STDERR);
  EncapChannelState *state_out =
    findChannelState(std_out, tcl_stdout_, tcl_encap_stdout_);
  EncapChannelState *state_err =
    findChannelState(std_err, tcl_stderr_, tcl_encap_stderr_);
  EncapChannelState *state = state_out ? state_out : state_err;
  if (tcl_stdout_ || tcl_stderr_) {
    if (state)
      flush();
    else {
      state = new EncapChannelState;
      state->owner_thread = std::this_thread::get_id();
      // Tcl_GetStdChannel returns null when the process has no such channel.
      if (tcl_stdout_) {
        tcl_encap_stdout_ = Tcl_StackChannel(interp,
                                             &tcl_encap_type_stdout,
                                             state,
                                             TCL_WRITABLE,
                                             tcl_stdout_);
        if (tcl_encap_stdout_) {
          state->stdout_chan = tcl_stdout_;
          state->channel_refs++;
        }
      }
      if (tcl_stderr_) {
        tcl_encap_stderr_ = Tcl_StackChannel(interp,
                                             &tcl_encap_type_stdout,
                                             state,
                                             TCL_WRITABLE,
                                             tcl_stderr_);
        if (tcl_encap_stderr_) {
          state->stderr_chan = tcl_stderr_;
          state->channel_refs++;
        }
      }
      if (state->channel_refs == 0) {
        delete state;
        state = nullptr;
      }
    }
    if (state) {
      std::scoped_lock lock(state->mutex);
      std::erase(state->reports, this);
      state->reports.push_back(this);
      channel_state_ = state;
    }
  }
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
  int error_code;
  ClientData clientData = Tcl_GetChannelInstanceData(channel);
  return output_proc(clientData,
                     const_cast<char *>(buffer),
                     length,
                     &error_code);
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
  EncapChannelState *state =
      reinterpret_cast<EncapChannelState *>(instanceData);
  std::scoped_lock lock(state->mutex);
  if (!state->reports.empty())
    return state->reports.back()->printString(buf, toWrite);
  else
    return toWrite;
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
closeChannel(EncapChannelState *state)
{
  ReportTcl *report = nullptr;
  bool delete_state = false;
  {
    std::scoped_lock lock(state->mutex);
    if (!state->reports.empty())
      report = state->reports.back();
    state->channel_refs--;
    if (state->channel_refs == 0) {
      state->stdout_chan = nullptr;
      state->stderr_chan = nullptr;
      delete_state = state->reports.empty();
    }
  }
  if (report) {
    report->logEnd();
    report->redirectFileEnd();
    report->redirectStringEnd();
  }
  if (delete_state)
    delete state;
  return 0;
}

static int
encapClose2Proc(ClientData instanceData,
                Tcl_Interp *,
                int)
{
  return closeChannel(reinterpret_cast<EncapChannelState *>(instanceData));
}

#if TCL_MAJOR_VERSION < 9

static int
encapCloseProc(ClientData instanceData,
               Tcl_Interp *)
{
  return closeChannel(reinterpret_cast<EncapChannelState *>(instanceData));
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
