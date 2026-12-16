// SPDX-License-Identifier: MIT
#include <algorithm>
#include <cmath>
#include <cstdio>
#include "gfx/plot.h"
#include "screens/screens.h"

namespace ui {
namespace {

struct Status {
  const char* title;
  const char* detail;
  int completed;
  Color color;
  const char* brief = nullptr;  // shorter detail for narrow panels
};

Status status(const UiModel& m) {
  using P = opz::ConnectionPhase;
  switch (m.phase) {
    case P::Searching: return {"SEARCHING","LOOKING FOR OP-Z",0,pal::kBlue};
    case P::Connecting: return {"CONNECTING","OPENING MIDI SESSION",1,pal::kBlue,"OPENING SESSION"};
    case P::Synchronizing: {
      const char* detail = m.receivingBank ? "RECEIVING PATTERN BANK" :
                           m.syncAnswered ? "WAITING FOR PATTERN BANK" :
                           m.syncStalled ? "NO REPLY FROM OP-Z" : "WAITING FOR OP-Z";
      const char* brief = m.receivingBank ? "RECEIVING BANK" : m.syncAnswered ? "WAITING FOR BANK" :
                          m.syncStalled ? "NO REPLY" : nullptr;
      return {"SYNCING",detail,2,m.syncStalled ? pal::kRec : pal::kBlue,brief};
    }
    case P::Connected: return {"CONNECTED",m.live ? "PATTERN BANK READY" : "WAITING FOR PATTERN BANK",3,pal::kGreen,
                                m.live ? "BANK READY" : "WAITING FOR BANK"};
    case P::Reconnecting: return {"RECONNECTING","RESTORING MIDI LINK",1,pal::kBlue,"RESTORING LINK"};
    case P::Disconnected: return {"DISCONNECTED","OP-Z LINK LOST",0,pal::kRec};
  }
  return {"DISCONNECTED","OP-Z LINK LOST",0,pal::kRec};
}

void linkGraphic(const Plot& p, const Status& state, const Scene& s) {
  for (int i = 0; i < 3; ++i) {
    const float x = .21f + .29f*i;
    const Color c = i < state.completed ? state.color : pal::kDim1;
    for (int j = 0; j < 8; ++j) p.line({x,.13f+.09f*j},{x,.16f+.09f*j},pal::kHair);
    p.stroke({{x-.115f,.51f},{x,.35f},{x+.115f,.51f},{x,.67f},{x-.115f,.51f},{x,.76f},{x+.115f,.51f}},c,1.35f);
    p.cross({x,.84f},c,2.4f);
    p.node({x,.51f},c,3.8f,i >= state.completed);
  }
  using P = opz::ConnectionPhase;
  if (s.m.phase == P::Searching) {
    const Point arcs[2][4] = {{{.10f,.34f},{.21f,.14f},{.34f,.13f},{.47f,.25f}},
                              {{.52f,.25f},{.65f,.13f},{.77f,.15f},{.91f,.34f}}};
    for (const auto& a : arcs) p.curve(a[0],a[1],a[2],a[3],state.color,1.55f);
    // The dot rides each arc in turn, so it stays on the drawn line.
    const float u = static_cast<float>(fmod(std::max(0.0,s.now) * .8, 1)) * 2;
    const auto& a = arcs[u < 1 ? 0 : 1];
    p.node(Plot::bezier(a[0],a[1],a[2],a[3],u < 1 ? u : u-1),state.color,2.7f);
  } else if (s.m.phase == P::Disconnected) {
    p.line({.44f,.42f},{.56f,.60f},state.color,1.8f);
    p.line({.56f,.42f},{.44f,.60f},state.color,1.8f);
  } else if (state.completed == 1) {
    p.stroke({{.10f,.51f},{.32f,.51f},{.41f,.19f},{.57f,.19f}},state.color,1.6f);
  } else {
    p.stroke({{.10f,.51f},{.32f,.51f},{.41f,.19f},{.59f,.19f},{.69f,.32f},{.84f,.32f}},state.color,1.6f);
    if (state.completed == 3) p.line({.84f,.32f},{.92f,.16f},state.color,1.6f);
  }
}

}  // namespace

void drawConnection(Scene& s) {
  const auto& l = s.L;
  Canvas& c = s.c;
  const int margin = l.m;
  const int width = l.w - 2*margin;
  const int lab = l.lab;
  c.text(margin,11,"OP-Z",lab,pal::kInk);
  c.text(l.w-margin,11,"LINK",lab,pal::kDim3,Align::Right);
  c.hline(margin,l.header.y1()-2,width,pal::kHair);

  const Status view = status(s.m);
  const bool wide=l.sideBySide;
  const Rect r{margin,l.header.y1()+6,width,l.h-l.header.y1()-46};
  const int artWidth = r.w*38/100, artHeight = std::min(r.h-23,artWidth*3/4);
  const Rect art = wide ? Rect{r.x,r.cy()-artHeight/2,artWidth,artHeight}
                        : Rect{r.x+r.w/7,r.y+5,r.w*5/7,r.h*43/100};
  if (art.w > 24 && art.h > 25) linkGraphic({c,art},view,s);
  const int labelX = wide ? art.x1()+20 : l.w/2;
  const int top = wide ? r.cy()-57 : art.y1()+18;
  const int textWidth = wide ? r.x1()-labelX : r.w;
  if (textWidth <= 0) return;
  const Align align = wide ? Align::Left : Align::Center;
  const char* const stages[] = {"01  FIND","02  LINK","03  SYNC"};
  c.text(labelX,top,stages[std::min(view.completed,2)],lab,view.color,align);
  int size = 34;
  while (size > 14 && Canvas::displayWidth(view.title,size)>textWidth) --size;
  c.display(labelX,top+22,view.title,size,pal::kInk,align);
  const int detail=top+size+37;
  const char* detailText = view.brief && Canvas::textWidth(view.detail,lab) > textWidth ? view.brief : view.detail;
  c.text(labelX,detail,detailText,lab,pal::kDim3,align);
  if (s.m.phase == opz::ConnectionPhase::Synchronizing) {
    const int progressY=detail+28, reserve=67;
    const int x0=wide ? labelX : r.x, slot=(textWidth-reserve)/20;
    if (slot >= 3 && progressY < l.h-42) {
      const int lit=s.m.syncPercent>=0 ? s.m.syncPercent/5 : -1;
      const int chase=static_cast<int>(fmod(std::max(0.0,s.now)*9,20.0));
      for (int i=0; i<20; ++i) {
        const bool bright=lit>=0 ? i<lit : !s.m.syncStalled && (i+20-chase)%20<3;
        c.fillRect(x0+i*slot,progressY+5,slot-2,3,bright ? view.color : pal::kHair);
      }
      char pct[8];
      if (s.m.syncPercent>=0) snprintf(pct,sizeof pct,"%u%%",static_cast<unsigned>(s.m.syncPercent));
      else snprintf(pct,sizeof pct,"--");
      c.display(x0+textWidth,progressY-7,pct,25,view.color,Align::Right);
    }
  }

  c.hline(margin,l.h-36,width,pal::kHair);
  const char* const names[]={"FIND","LINK","SYNC"};
  const int groupWidth=std::min(86,width/3), x0=l.w/2-(groupWidth*3)/2;
  for (int i=0;i<3;++i) {
    const int x=x0+i*groupWidth+7;
    const bool lit=i<view.completed;
    c.fillCircle(x,l.h-20,2.6f,lit ? view.color : pal::kDim1);
    c.text(x+9,l.h-27,names[i],lab,lit ? pal::kInk : pal::kDim3);
  }
}

}  // namespace ui
