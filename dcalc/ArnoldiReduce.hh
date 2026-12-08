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

// (c) 2018 Nefelus, Inc.
//
// Author: W. Scott

#pragma once

#include <map>

#include "Transition.hh"
#include "NetworkClass.hh"
#include "ParasiticsClass.hh"
#include "SdcClass.hh"
#include "StaState.hh"

namespace sta {

class ConcreteParasiticNetwork;
class ConcreteParasiticNode;
class Scene;

class rcmodel;
struct ts_edge;
struct ts_point;

using ArnolidPtMap = std::map<ParasiticNode*, int>;

class ArnoldiReduce : public StaState
{
public:
  ArnoldiReduce(StaState *sta);
  ~ArnoldiReduce() override;
  rcmodel *reduceToArnoldi(Parasitic *parasitic,
                           const Pin *drvr_pin,
                           float coupling_cap_factor,
                           const RiseFall *rf,
                           const Scene *scene,
                           const MinMax *min_max);

protected:
  void loadWork();
  rcmodel *makeRcmodelDrv();
  void allocPoints();
  void allocTerms(int nterms);
  ts_point *findPt(ParasiticNode *node);
  void makeRcmodelDfs(ts_point *pdrv);
  void getRC();
  float pinCapacitance(ParasiticNode *node);
  void setTerms(ts_point *pdrv);
  void makeRcmodelFromTs();
  rcmodel *makeRcmodelFromW();
  
  Parasitics *parasitics_{nullptr};
  ConcreteParasiticNetwork *parasitic_network_{nullptr};
  const Pin *drvr_pin_{nullptr};
  float coupling_cap_factor_{0.0};
  const RiseFall *rf_{nullptr};
  const Scene *scene_{nullptr};
  const MinMax *min_max_{nullptr};
  // ParasiticNode -> ts_point index.
  ArnolidPtMap pt_map_;

  // rcWork
  ts_point *ts_pointV;
  int ts_pointN{0};
  int ts_pointNmax{1024};
  static const int ts_point_count_incr_;
  ts_edge *ts_edgeV;
  int ts_edgeN{0};
  int ts_edgeNmax{1024};
  static const int ts_edge_count_incr_;
  ts_edge **ts_eV;
  ts_edge **ts_stackV;
  int *ts_ordV;
  ts_point **ts_pordV;
  int ts_ordN{0};

  int termNmax{256};
  int termN{0};
  ts_point *pterm0{nullptr};
  const Pin **pinV; // fixed order, offset from pterm0
  int *termV; // from drv-ordered to fixed order
  int *outV;  // from drv-ordered to ts_pordV

  int dNmax{8};
  double *d;
  double *e;
  double *U0;
  double **U;

  double ctot_{0.0};
  double sqc_{0.0};
  double *_u0, *_u1;
  double *y, *iv;
  double *c, *r;
  int    *par;
  int order{0};
};

} // namespace sta
