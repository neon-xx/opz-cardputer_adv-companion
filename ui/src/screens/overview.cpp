// SPDX-License-Identifier: MIT
// Views held by the physical OP-Z keys.
#include <algorithm>
#include <cstdio>
#include "gfx/plot.h"
#include "screens/screens.h"

namespace ui {
namespace {

void corners(Canvas& c, Rect r, Color color, int d) {
  for (const int x : {r.x, r.x1() - 1}) {
    for (const int y : {r.y, r.y1() - 1}) {
      c.hline(x == r.x1() - 1 ? x - d + 1 : x, y, d, color);
      c.vline(x, y == r.y1() - 1 ? y - d + 1 : y, d, color);
    }
  }
}

const char* shortLock(int i) {
  static constexpr const char* names[] = {"P1","P2","ATK","DEC","SUS","REL","FX1","FX2","FLT",
                                          "RES","PAN","LVL","GLD","DEP","RATE","DST","SHP","STY"};
  return names[i];
}

void drawTrackGrid(Scene& s, Rect r, int first, int count) {
  const int x0 = r.x + 49, w = r.x1() - x0;
  const int row = (r.h - 20) / count;
  if (row < 6 || w < 32) return;
  auto stepX = [&](int i) { return x0 + (2*i + 1) * w / 32; };
  Canvas& c = s.c;
  for (int i = 0; i < 16; i += 4) {
    char b[8];
    snprintf(b,sizeof b,"%02u",static_cast<unsigned>(i)+1);
    c.text(stepX(i),r.y,b,s.L.lab,pal::kDim2,Align::Center);
  }
  for (int n = 0; n < count; ++n) {
    const int t = first+n, y = r.y + 21 + n*row;
    const auto& tv = s.m.tracks[t];
    const bool selected = s.m.track == t, off = tv.muted || tv.audioMuted;
    const Color color = trackColor(t);
    if (selected) {
      c.fillRect(r.x-2,y,r.w+2,row-1,dim(color,35));
      c.hline(r.x-2,y+row-1,r.w+2,dim(color,150));
    }
    const Color labelInk = tv.muted ? pal::kRec : tv.audioMuted ? pal::kWarn : selected ? color : pal::kInk;
    if (row >= 12) {
      const int ih = std::min(row - 4, 14);
      c.icon(r.x,y+(row-ih)/2,t,ih,labelInk);
    }
    else if (selected) c.hline(r.x,y+row/2,20,labelInk);
    for (int i = 0; i < 16; ++i) {
      const auto& st = tv.steps[i];
      const bool valid = s.m.hasPattern && i < tv.stepCount;
      const bool on = valid && st.on(), playing = valid && s.m.playing && tv.playStep == i;
      const int x = stepX(i), cy = y+row/2;
      if (playing) c.frame({x-4,cy-4,9,9},selected ? pal::kOk : pal::kDim2);
      const Color fill = playing && selected ? pal::kOk : on ? dim(color,off ? 90 : 230) :
                         valid ? pal::kDim1 : pal::kHair;
      c.fillCircle(x,cy,on ? 2.45f : 1.15f,fill);
      if (valid && st.component) c.px(x+3,cy-3,pal::kWarn);
      if (valid && st.lock) c.hline(x-1,cy+4,3,pal::kViolet);
    }
  }
}

void notes(Scene& s, Rect r) {
  const auto& h = s.m.held;
  s.c.text(r.x, r.y, "NOTE", s.L.lab, pal::kDim3);
  s.c.text(r.x1(), r.y, "VEL", s.L.lab, pal::kDim3, Align::Right);
  if (!h.noteCount) {
    s.c.text(r.x, r.y + 27, "EMPTY", s.L.lab, pal::kDim2);
    return;
  }
  const int row = Canvas::textHeight(s.L.lab) + 10;
  const bool columns = !s.L.sideBySide;
  const int count = std::min<int>(h.noteCount, std::max(0,(r.h - 19)/row) * (columns ? 2 : 1));
  for (int i = 0; i < count; ++i) {
    const int x = r.x+(columns ? (i%2)*(r.w/2) : 0), y = r.y+21+(columns ? i/2 : i)*row;
    const int width = columns ? r.w/2-5 : r.w;
    char name[16], vel[8];
    snprintf(vel,sizeof vel,"%u",static_cast<unsigned>(h.velocity[i]));
    s.c.text(x,y,noteName(h.note[i],name),s.L.lab,pal::kInk);
    s.c.text(x+width,y,vel,s.L.lab,pal::kDim3,Align::Right);
    const int bar = width - 80;
    if (bar > 0) {
      s.c.hline(x+43,y+7,bar,pal::kHair);
      s.c.fillRect(x+43,y+6,bar * std::min<int>(127,h.velocity[i])/127,2,pal::kBlue);
    }
  }
}

void stepDetails(Scene& s, Rect r) {
  const auto& h = s.m.held;
  Canvas& c = s.c;
  const int lab = s.L.lab;
  c.text(r.x,r.y,"COMPONENTS",lab,pal::kDim3);
  const int width = r.w / 7;
  const bool showValues = r.h >= 137 && width >= 25;
  const int rowH = showValues ? 36 : 24;
  // Boxes follow the OP-Z manual order; the StateSync mask uses another bit order (docs/research/protocol.md).
  static constexpr uint8_t kBit[14] = {0, 10, 8, 3, 4, 5, 6, 7, 9, 11, 2, 1, 12, 13};
  for (int i = 0; i < 14; ++i) {
    const int x = r.x+(i%7)*width, y = r.y+21+(i/7)*rowH;
    const int bit = kBit[i];
    const bool enabled = (h.componentMask >> bit) & 1;
    const Color color = enabled ? pal::kWarn : pal::kDim2;
    char name[8];
    c.frame({x,y,width-5,20},enabled ? pal::kWarn : pal::kHair);
    if (width > 20) c.icon(x+(width-5)/2,y+4,Canvas::kStepIcon+i,12,color,Align::Center);
    if (enabled && showValues) {
      snprintf(name,sizeof name,"%u",static_cast<unsigned>(h.componentValue[bit]));
      c.text(x+(width-5)/2,y+22,name,lab,pal::kInk,Align::Center);
    }
  }

  const int y = r.y+22+2*rowH+4;
  c.text(r.x,y,"PARAMETER LOCKS",lab,pal::kDim3);
  const int hRow = Canvas::textHeight(lab)+7, wCol = r.w/2;
  const int visible = std::max(0,(r.y1() - y - 20)/hRow)*2;
  int shown=0;
  for (int i=0; i<static_cast<int>(opz::kSoundParams) && shown<visible; ++i) {
    if (!(h.lockMask & (1u<<i))) continue;
    const int x = r.x+(shown%2)*wCol, yy = y+19+(shown/2)*hRow;
    char value[8];
    snprintf(value,sizeof value,"%u",static_cast<unsigned>(h.lockValue[i]));
    c.text(x,yy,shortLock(i),lab,pal::kViolet);
    c.text(x+wCol-6,yy,value,lab,pal::kInk,Align::Right);
    ++shown;
  }
  if (!h.lockMask) c.text(r.x,y+19,"--",lab,pal::kDim2);
}

}  // namespace

void drawTracks(Scene& s) {
  drawHeader(s,"TRACKS");
  Canvas& c = s.c;
  const auto& l = s.L;
  Rect r{l.m,l.header.y1()+11,l.w-2*l.m,l.h-l.header.y1()-39};
  if (l.sideBySide && r.w >= 410) {
    const int w = r.w/2;
    drawTrackGrid(s,{r.x,r.y,w-10,r.h},0,8);
    c.vline(r.x+w,r.y,r.h,pal::kHair);
    drawTrackGrid(s,{r.x+w+10,r.y,r.w-w-10,r.h},8,8);
  } else {
    drawTrackGrid(s,r,0,16);
  }
  c.text(r.x,l.h-23,s.m.hasPattern ? "16 TRACKS" : "WAITING FOR PATTERN",l.lab,pal::kDim3);
  if (s.m.hasPattern && s.m.playing) {
    char b[16];
    const unsigned step = s.m.track >= 0 ? s.m.tracks[s.m.track].playStep : s.m.patternStep;
    snprintf(b,sizeof b,"STEP %02u",step+1);
    c.text(r.x1(),l.h-23,b,l.lab,pal::kOk,Align::Right);
  }
}

void drawMixer(Scene& s) {
  drawHeader(s,"MIXER");
  Canvas& c = s.c;
  const auto& l = s.L;
  const Rect r{l.m,l.header.y1()+11,l.w-2*l.m,l.h-l.header.y1()-22};
  const int selected = s.m.track;
  // The OP-Z sends the levels only when one changes: holding MIXER and turning a group dial (drum, synth,
  // punch, master) should send them all. Until then say so, and still show the mutes.
  bool anyLevel = false;
  for (const auto& tv : s.m.tracks) anyLevel |= tv.levelKnown;
  c.text(r.x,r.y,!anyLevel ? "TURN A DIAL TO SHOW LEVELS" : s.m.levelsStale ? "LAST KNOWN GAIN" : "SET GAIN",l.lab,
         anyLevel && !s.m.levelsStale ? pal::kOk : pal::kDim3);
  if (selected >= 0 && anyLevel) {
    char level[8];
    const auto& tv=s.m.tracks[selected];
    if (tv.levelKnown) snprintf(level,sizeof level,"%02u",static_cast<unsigned>(tv.level));
    else snprintf(level,sizeof level,"--");
    c.display(r.x1(),r.y-3,level,26,trackColor(selected),Align::Right);
    c.icon(r.x1()-Canvas::displayWidth(level,26)-10,r.y+4,selected,14,pal::kDim3,Align::Right);
  }
  const int rowCount = r.w >= 250 ? 1 : 2;
  const int perRow = 16/rowCount, bandHeight = (r.h-35)/rowCount;
  const bool stagger = r.w/perRow < Canvas::iconWidth(3,14) + 3;
  for (int t = 0; t < 16; ++t) {
    const auto& tv = s.m.tracks[t];
    const int group = t/perRow, col = t%perRow;
    const int x = r.x+(2*col+1)*r.w/(2*perRow);
    const int top = r.y+37+group*bandHeight, bottom = top+bandHeight-(stagger ? 55 : 43);
    if (bottom <= top) continue;
    c.vline(x,top,bottom-top+1,pal::kDim1);
    for (int i = 0; i <= 6; ++i)
      c.hline(x-3,top+(bottom-top)*i/6,7,pal::kHair);
    if (tv.levelKnown) {
      const int y = bottom-tv.level*(bottom-top)/255;
      const Color levelColor = tv.muted ? pal::kRec : tv.audioMuted ? pal::kWarn : trackColor(t);
      if (t == selected && !tv.muted && !tv.audioMuted) c.fillCircle(x,y,4.0f,levelColor);
      else c.ring(x,y,4.0f,1.4f,levelColor);
      if (tv.muted || tv.audioMuted) c.line(x-4,y+4,x+4,y-4,1.25f,levelColor);
    }
    if (tv.noteAge <= 10) c.fillCircle(x,top-8,2.7f,trackColor(t),255-tv.noteAge*20);
    const int y = bottom+12 + (stagger ? (col&1)*16 : 0);
    c.icon(x,y,t,14,t == selected ? pal::kInk : pal::kDim3,Align::Center);
    if (t == selected) c.hline(x-7,y+19,15,trackColor(selected));
  }
  if (rowCount == 1) for (int i = 0; i < 4; ++i)
    c.hline(r.x+i*r.w/4+3,r.y1(),r.w/4-6,pal::kDim1);
}

void drawProject(Scene& s) {
  drawHeader(s,"PROJECT");
  const auto& l = s.L;
  const auto& m = s.m;
  Canvas& c = s.c;
  const Rect r{l.m,l.header.y1()+12,l.w-2*l.m,l.h-l.header.y1()-24};
  const bool wide = l.sideBySide;
  const int width = r.w*30/100;
  const int height = std::min(l.h >= 400 && wide ? 90 : 70,std::max(28,r.h-74));
  char b[8];
  c.text(r.x,r.y,"PROJECT",l.lab,pal::kDim3);
  if (m.project > 0) snprintf(b,sizeof b,"%02d",m.project);
  else snprintf(b,sizeof b,"--");
  c.display(r.x,r.y+23,b,height,m.project > 0 ? pal::kInk : pal::kDim2);
  if (m.pattern > 0) snprintf(b,sizeof b,"%02d",m.pattern);
  else snprintf(b,sizeof b,"--");
  const int patternX = wide ? r.x : r.cx();
  const int patternY = wide ? r.y+height+44 : r.y;
  c.text(patternX,patternY,"PATTERN",l.lab,pal::kDim3);
  c.display(patternX,patternY+21,b,wide ? 33 : height,m.pattern > 0 ? pal::kGreen : pal::kDim2);
  const Rect bank = wide ? Rect{r.x+width+16,r.y,r.w-width-16,r.h}
                         : Rect{r.x,r.y+height+53,r.w,r.h-height-53};
  if (wide) c.vline(bank.x-10,r.y+3,r.h-9,pal::kHair);
  c.text(bank.x,bank.y,"PATTERN BANK",l.lab,pal::kDim3);
  const int cw = bank.w/4, ch = (bank.h-22)/4;
  if (ch < 15 || cw < 30) return;
  for (int i=0; i<16; ++i) {
    const int x=bank.x+(i%4)*cw+4, y=bank.y+23+(i/4)*ch+ch/2;
    const bool cur=m.pattern==i+1, on=m.hasPattern && m.patternHasNotes[i], used=m.hasPattern && m.patternInUse[i];
    const Color color = cur ? pal::kGreen : on ? pal::kBlue : used ? pal::kDim3 : pal::kDim1;
    if (cur) corners(c,{x-3,y-12,cw-12,25},color,6);
    if (on) c.fillCircle(x+7,y,3.2f,color);
    else c.ring(x+7,y,2.5f,1,color);
    snprintf(b,sizeof b,"%02u",static_cast<unsigned>(i)+1);
    c.text(x+17,y-7,b,l.lab,cur ? pal::kInk : pal::kDim3);
    if (cw>59) c.hline(x+41,y,cw-56,cur ? dim(color,160) : pal::kHair);
  }
}

void drawTempo(Scene& s) {
  drawHeader(s,"TEMPO");
  const auto& l = s.L;
  const auto& m = s.m;
  Canvas& c = s.c;
  const Rect r{l.m,l.header.y1()+14,l.w-2*l.m,l.h-l.header.y1()-29};
  const bool wide = l.sideBySide;
  const int cut = r.x+r.w*45/100;
  char b[16];
  if (m.tempoKnown) snprintf(b,sizeof b,"%u",static_cast<unsigned>(m.tempo));
  else snprintf(b,sizeof b,"---");
  int height = std::min(l.h >= 400 && wide ? 109 : 86,r.h/2);
  const int span = wide ? cut-r.x-10 : r.w;
  while (height > 18 && Canvas::displayWidth("888",height) > span) --height;
  const int centerY = wide ? r.y + std::max(0,(r.h-height-56)/2) : r.y;
  c.text(r.x,centerY,"BPM",l.lab,pal::kBlue);
  c.display(r.x,centerY+24,b,height,m.tempoKnown ? pal::kBlue : pal::kDim2);
  c.text(r.x,centerY+height+36,m.playing ? "PLAYING" : "STOPPED",l.lab,m.playing ? pal::kOk : pal::kDim3);
  if (wide) c.vline(cut,r.y,r.h,pal::kHair);

  const Rect beat = wide ? Rect{cut+20,r.y+std::max(0,(r.h-144)/2),r.x1()-cut-20,std::min(r.h,144)} :
                           Rect{r.x,r.y+height+65,r.w,r.h-height-65};
  if (beat.h < 88 || beat.w < 70) return;
  c.text(beat.x,beat.y,"BEAT",l.lab,pal::kDim3);
  const int baseline = beat.y+std::min(51,beat.h/2-2);
  c.hline(beat.x,baseline,beat.w,pal::kDim1);
  const int active=m.playing ? (m.patternStep/4)%4 : -1;
  for (int i=0; i<4; ++i) {
    const int x = beat.x+(2*i+1)*beat.w/8;
    const bool lit = i==active;
    const Color color = lit ? pal::kOk : i==0 ? pal::kBlue : pal::kDim1;
    c.line(x-8,baseline,x,baseline-17,lit ? 1.8f : 1.15f,color);
    c.line(x,baseline-17,x+8,baseline,lit ? 1.8f : 1.15f,color);
    c.fillCircle(x,baseline-5,lit ? 3.0f : 1.6f,color);
    snprintf(b,sizeof b,"%02u",static_cast<unsigned>(i)+1);
    c.text(x,baseline+7,b,l.lab,lit ? pal::kInk : pal::kDim3,Align::Center);
  }
  const int swingY = baseline+35;
  c.text(beat.x,swingY,"SWING",l.lab,pal::kDim3);
  if (m.swingKnown) snprintf(b,sizeof b,m.swing==127 ? "50%%" : "RAW %u",static_cast<unsigned>(m.swing));
  else snprintf(b,sizeof b,"--");
  c.display(beat.x1(),swingY-4,b,28,m.swingKnown ? pal::kWarn : pal::kDim2,Align::Right);
  drawRuler(c,beat.x+1,beat.x1()-2,swingY+38,m.swingKnown ? m.swing : -1,pal::kWarn,true);
}

void drawStepDetail(Scene& s) {
  drawHeader(s,"STEP");
  const auto& h = s.m.held;
  const auto& l = s.L;
  Canvas& c = s.c;
  if (!h.active) {
    c.display(l.w/2,l.h/2,"NO STEP",24,pal::kDim2,Align::Center);
    return;
  }
  const Rect r=l.body;
  const bool wide=l.sideBySide;
  const int split1 = r.x+r.w/5, split2 = r.x+r.w/2;
  const Rect noteBox = wide ? Rect{split1+12,r.y,split2-split1-22,r.h} :
                              Rect{r.x+115,r.y,r.w-115,r.h*41/100};
  const Rect detail = wide ? Rect{split2+12,r.y,r.x1()-split2-12,r.h} :
                             Rect{r.x,noteBox.y1()+8,r.w,r.y1()-noteBox.y1()-8};
  if (wide) {
    c.vline(split1,r.y,r.h,pal::kHair);
    c.vline(split2,r.y,r.h,pal::kHair);
  }
  c.text(r.x,r.y,"HELD",l.lab,pal::kWarn);
  char b[16];
  snprintf(b,sizeof b,"%02u",static_cast<unsigned>(h.step)+1);
  c.display(r.x,r.y+22,b,51,pal::kWarn);
  if (s.m.track >= 0) {
    snprintf(b,sizeof b,"%u STEPS",static_cast<unsigned>(s.m.tracks[s.m.track].stepCount));
    c.text(r.x,r.y+84,b,l.lab,pal::kDim3);
  }
  notes(s,noteBox);
  stepDetails(s,detail);
  if (s.m.track >= 0) drawStepStrip(s,l.steps,s.m.track);
}

}  // namespace ui
