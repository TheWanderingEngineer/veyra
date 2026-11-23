// Fragment shaders of the animated new tab backgrounds (GLSL ES 1.00, WebGL 1). Everything is generated from math:
// no textures, images or downloads. Each scene draws one full-screen triangle at a reduced resolution (the
// canvas is upscaled by CSS, which suits these soft, out-of-focus looks).
//
// Uniforms: R = render size in px, T = scene time in seconds (already scaled by the motion setting), D = 1 in the
// dark theme, 0 in the light theme (only "flow" uses it). Helpers in PRELUDE: h21/h22 hashes, value noise, fbm,
// and a static dither that keeps the slow gradients free of banding.
import type { AnimatedBackground } from '../config';

export const VERTEX = `attribute vec2 a;void main(){gl_Position=vec4(a,0.,1.);}`;

export const PRELUDE = `precision highp float;
uniform vec2 R;uniform float T;uniform float D;
float h21(vec2 p){p=fract(p*vec2(123.34,456.21));p+=dot(p,p+45.32);return fract(p.x*p.y);}
vec2 h22(vec2 p){float n=h21(p);return vec2(n,h21(p+n+17.1));}
float noise(vec2 p){vec2 i=floor(p),f=fract(p);vec2 u=f*f*(3.-2.*f);
return mix(mix(h21(i),h21(i+vec2(1.,0.)),u.x),mix(h21(i+vec2(0.,1.)),h21(i+vec2(1.,1.)),u.x),u.y);}
float fbm(vec2 p){float s=0.,a=.5;mat2 m=mat2(1.6,1.2,-1.2,1.6);for(int i=0;i<4;i++){s+=a*noise(p);p=m*p;a*=.5;}return s;}
vec3 dither(vec3 c){return c+(h21(gl_FragCoord.xy)-.5)/200.;}
mat2 rot(float a){float c=cos(a),s=sin(a);return mat2(c,-s,s,c);}
`;

// Aurora: green-to-violet curtains with vertical rays over a deep polar night, a sprinkle of stars, a dark
// horizon. Three ribbon layers meander slowly; the rays drift along each ribbon.
const aurora = `
float star(vec2 fc){vec2 c=floor(fc/5.);vec2 f=fract(fc/5.)-.5;float h=h21(c);if(h<.93)return 0.;
vec2 o=(h22(c+3.)-.5)*.6;float tw=.55+.45*sin(T*(.7+h*2.)+h*60.);return smoothstep(.32,0.,length(f-o))*tw*(h-.93)*14.;}
void main(){vec2 uv=gl_FragCoord.xy/R;vec2 p=vec2(uv.x*R.x/R.y,uv.y);
vec3 col=mix(vec3(.016,.05,.085),vec3(.008,.012,.04),smoothstep(0.,1.,uv.y));
col+=vec3(star(gl_FragCoord.xy))*.7*smoothstep(.25,.6,uv.y);
float t=T*.035;vec3 acc=vec3(0.);
for(int i=0;i<3;i++){float fi=float(i);
float x=p.x*(.55+fi*.22)+t*(1.+fi*.35)+fi*7.;
float y0=.38+fi*.07+.22*(fbm(vec2(x*.9,fi*3.1+t*.5))-.5)*2.;
float d=p.y-y0;
float c=smoothstep(-.025,0.,d)*exp(-max(d,0.)*(3.2+fi*1.3));
float rays=.45+.55*noise(vec2(x*22.+t*3.,fi*5.+t));
c*=rays*(.75+.25*sin(x*3.+t*2.));
vec3 base=mix(vec3(.12,1.,.62),vec3(.25,.75,1.),fi*.5);
vec3 cc=mix(base,vec3(.62,.32,1.),smoothstep(.05,.42,d));
acc+=cc*c*(.62-fi*.15);}
col+=acc*.85;
float ridge=.13+.035*fbm(vec2(p.x*2.3,3.))+.02*sin(p.x*1.7);
col=mix(col,vec3(.004,.012,.02),smoothstep(ridge+.004,ridge-.004,uv.y));
col+=vec3(.02,.09,.08)*exp(-abs(uv.y-ridge)*14.)*.6;
gl_FragColor=vec4(dither(col),1.);}`;

// Pastel flow: a slow, domain-warped mesh gradient. Soft pastels in the light theme, deep jewel tones in the
// dark theme.
const flow = `
void main(){vec2 uv=gl_FragCoord.xy/R;vec2 p=vec2(uv.x*R.x/R.y,uv.y)*1.3;float t=T*.045;
vec2 w=vec2(fbm(p+vec2(0.,t)),fbm(p+vec2(5.2,1.3)-t*.8));
float n=fbm(p+1.7*w+vec2(t*.4,-t*.3));
vec3 a=mix(vec3(.80,.78,.96),vec3(.10,.09,.23),D);
vec3 b=mix(vec3(.98,.84,.78),vec3(.25,.11,.27),D);
vec3 c=mix(vec3(.78,.92,.86),vec3(.06,.20,.23),D);
vec3 e=mix(vec3(.74,.85,.97),vec3(.08,.15,.31),D);
vec3 col=mix(a,b,smoothstep(.25,.75,n));
col=mix(col,c,smoothstep(.35,.85,w.x)*.8);
col=mix(col,e,smoothstep(.45,.95,w.y)*.7);
col+=mix(vec3(.04),vec3(.03,.02,.05),D)*(1.-uv.y);
gl_FragColor=vec4(dither(col),1.);}`;

// Soft lights: out-of-focus warm orbs drifting upward through a dusky plum-to-amber haze, each with a faint
// brighter rim like real lens bokeh.
const bokeh = `
void main(){vec2 uv=gl_FragCoord.xy/R;float as=R.x/R.y;vec2 p=vec2(uv.x*as,uv.y);
vec3 col=mix(vec3(.17,.07,.10),vec3(.05,.03,.09),uv.y);
col+=vec3(.30,.13,.05)*exp(-length(p-vec2(as*.3,-.1))*1.6)*.9;
for(int i=0;i<18;i++){float fi=float(i);vec2 h=h22(vec2(fi,fi*1.7));float h3=h21(vec2(fi*3.3,.7));
float r=.05+.13*h3*h3+.02;
float sp=.008+.012*h.y;
vec2 c=vec2(h.x*(as+.4)-.2+.05*sin(T*.12+fi),fract(h.y+T*sp)*(1.+2.*r)-r);
float d=length(p-c);
float disc=smoothstep(r,r*.84-.004,d);
float rim=smoothstep(r*.55,r*.95,d)*disc;
vec3 cc=mix(vec3(1.,.66,.34),vec3(1.,.42,.48),h.x);cc=mix(cc,vec3(1.,.86,.62),step(.72,h3));
float a=(.11+.10*h.y)*(.75+.25*sin(T*.4+fi*2.));
col+=cc*(disc*a+rim*a*.35)*(1.-col*.6);}
gl_FragColor=vec4(dither(col),1.);}`;

// Night sky: a slowly turning starfield with a hazy Milky Way and dust lanes, gentle twinkling, a rare shooting
// star, and a dark line of hills at the bottom.
const night = `
float stars(vec2 fc,float s,float th){vec2 c=floor(fc/s);vec2 f=fract(fc/s)-.5;float h=h21(c);if(h<th)return 0.;
vec2 o=(h22(c+9.)-.5)*.55;float tw=.6+.4*sin(T*(.8+h*2.5)+h*80.);float d=length(f-o);
return (smoothstep(.3,0.,d)+exp(-d*9.)*.25)*tw*(h-th)/(1.-th);}
void main(){vec2 uv=gl_FragCoord.xy/R;float as=R.x/R.y;
vec3 col=mix(vec3(.05,.06,.14),vec3(.012,.016,.05),smoothstep(0.,.9,uv.y));
vec2 q=(gl_FragCoord.xy-.5*R)*rot(T*.004);
vec2 m=rot(-.55)*(q/R.y);
float band=exp(-m.y*m.y*9.);
float haze=band*(.35+.65*fbm(m*3.+4.));
float dust=smoothstep(.5,.75,fbm(m*6.5+11.))*band;
col+=mix(vec3(.16,.14,.30),vec3(.30,.22,.26),fbm(m*2.))*haze*.55;
col-=vec3(.06,.05,.08)*dust;
col+=vec3(.92,.94,1.)*stars(q+R*.5,3.,.965)*.75;
col+=vec3(1.,.95,.86)*stars(q+R*.5+50.,7.,.975)*(1.+band);
float P=13.;float k=floor(T/P);float lt=fract(T/P)*P;vec2 sh=h22(vec2(k,2.));
if(lt<1.1){vec2 s0=vec2(.25+.6*sh.x,.62+.3*sh.y)*vec2(as,1.);vec2 dir=normalize(vec2(-.8,-.35));
vec2 pp=vec2(uv.x*as,uv.y)-s0-dir*lt*.55;float al=dot(pp,dir);float pe=length(pp-dir*al);
col+=vec3(.9,.95,1.)*smoothstep(.004,0.,pe)*smoothstep(-.16,0.,al)*step(al,0.)*sin(lt/1.1*3.1416)*.8;}
float hill=.1+.05*fbm(vec2(uv.x*as*1.6,1.))+.025*sin(uv.x*as*2.);
col=mix(col,vec3(.008,.01,.024),smoothstep(hill+.003,hill-.003,uv.y));
col+=vec3(.07,.06,.12)*exp(-abs(uv.y-hill)*18.)*.5;
gl_FragColor=vec4(dither(col),1.);}`;

// Rain on glass: a blurred night street of warm and teal lights behind a misted window; drops on the glass act as
// little lenses (sharper, inverted view), some slide down leaving a clear trail.
const rain = `
vec3 street(vec2 p,float s){float as=R.x/R.y;
vec3 c=mix(vec3(.07,.08,.11),vec3(.02,.025,.045),smoothstep(0.,1.,p.y));
c+=vec3(.12,.08,.05)*exp(-p.y*3.);
for(int i=0;i<20;i++){float fi=float(i);vec2 h=h22(vec2(fi*1.3,4.1));float h3=h21(vec2(fi,9.));
vec2 cpos=vec2(h.x*(as+.3)-.15,.08+.42*h.y);
if(h3>.65)cpos.x=mod(cpos.x+T*(.012+.02*h3)*(fi>8.?1.:-1.)+.3,as+.6)-.3;
float r=.035+.05*h3;float d=length(p-cpos);
vec3 lc=h3<.33?vec3(1.,.62,.28):h3<.6?vec3(1.,.32,.26):h3<.8?vec3(.30,.78,.86):vec3(1.,.88,.7);
c+=lc*smoothstep(r+s,r-s,d)*.32*(.8+.2*sin(T*.7+fi));}
return c;}
void main(){vec2 uv=gl_FragCoord.xy/R;float as=R.x/R.y;vec2 p=vec2(uv.x*as,uv.y);
float mask=0.,rim=0.,spec=0.,clear=0.;vec2 off=vec2(0.);
vec2 g=p*18.;vec2 id=floor(g);vec2 f=fract(g)-.5;vec2 h=h22(id);
float life=fract(T*.04+h.x*7.);
float r=max(.001,(.10+.22*h.y)*smoothstep(0.,.08,life)*smoothstep(1.,.7,life));
vec2 dv=f-(h22(id+5.)-.5)*.5;float d=length(dv);
if(h.y>.6){mask=smoothstep(r,r*.7,d);rim=mask*smoothstep(r*.45,r,d);
spec=smoothstep(r*.28,0.,length(dv-vec2(-.3,.35)*r))*mask;off=-dv/18.*7.;}
for(int L=0;L<2;L++){float fl=float(L);float n=9.+fl*5.;float ci=floor(p.x*n);vec2 hh=h22(vec2(ci,fl*7.+3.));
if(hh.x<.5){float tt=T*(.05+.07*hh.y)+hh.x*13.;
float y=1.15-1.3*fract(tt+.04*sin(tt*9.4));
float wob=.004*sin(p.y*40.+hh.y*9.)+.0025*sin(p.y*93.);
float cx=(ci+.5)/n+(hh.y-.5)*.4/n+wob;
float rr=.010+.008*hh.y;
vec2 dd=vec2(p.x-cx,(p.y-y)*.8);float dist=length(dd);
float m=smoothstep(rr,rr*.65,dist);
if(m>mask){mask=m;off=-dd*6.;rim=m*smoothstep(rr*.45,rr,dist);
spec=smoothstep(rr*.3,0.,length(dd-vec2(-.3,.3)*rr))*m;}
float ab=p.y-y;
float tr=smoothstep(rr*.7,rr*.25,abs(p.x-cx))*smoothstep(0.,.015,ab)*smoothstep(.3,.02,ab);
clear=max(clear,tr);
float bead=smoothstep(.45,.2,length(vec2((p.x-cx)/rr,(fract(ab*45.+hh.y)-.5)*2.2)))*tr*step(.6,h21(vec2(ci,floor(ab*45.+hh.y))));
if(bead>mask){mask=bead;off=-vec2(p.x-cx,0.)*1.5;rim=bead*.5;spec=0.;}}}
float blur=mix(.08,.03,max(mask,clear*.5));
vec3 col=street(p+off*mask,blur)*(1.+.35*mask);
col=mix(col,col*.85+vec3(.035,.04,.05),(1.-max(mask,clear*.8))*.4);
col=mix(col,col*.7,rim*.35);
col+=vec3(.8,.85,.9)*spec*.5;
gl_FragColor=vec4(dither(col),1.);}`;

// Snowfall: four parallax layers of flakes swaying down a blue winter dusk, a soft warm glow on the horizon and
// two lines of pine trees fading into the haze.
const snow = `
float pines(float x,float s,float seed,float base,float hgt){float y=base;float c=floor(x*s);
for(int k=-1;k<=1;k++){float ci=c+float(k);float h=h21(vec2(ci,seed));
float cx=(ci+.5+(h-.5)*.7)/s;float w=(.16+.12*fract(h*3.7))/s;float th=hgt*(.5+.5*fract(h*7.3));
float d=abs(x-cx)/w;float tier=.06*th*abs(sin(d*0.+(1.-d)*9.));
if(h>.12)y=max(y,base+th*(1.-d)-tier*step(d,1.));}
return y;}
void main(){vec2 uv=gl_FragCoord.xy/R;float as=R.x/R.y;vec2 p=vec2(uv.x*as,uv.y);
vec3 col=mix(vec3(.22,.27,.40),vec3(.06,.08,.16),smoothstep(.05,1.,uv.y));
col+=vec3(.30,.20,.16)*exp(-uv.y*6.)*.55;
col+=vec3(.10,.10,.14)*exp(-length(p-vec2(as*.8,.9))*3.)*.6;
float far=pines(p.x,7.,1.,.12,.10);col=mix(col,vec3(.17,.21,.31),smoothstep(far+.002,far-.002,uv.y));
float mist=exp(-abs(uv.y-.12)*20.);col+=vec3(.08,.09,.12)*mist*.5;
float near=pines(p.x+3.,4.5,2.,.035,.15);col=mix(col,vec3(.05,.07,.12),smoothstep(near+.002,near-.002,uv.y));
float ground=.045+.012*sin(p.x*2.3)+.008*sin(p.x*5.1+1.);col=mix(col,vec3(.26,.30,.42)*(.7+.3*uv.y/.05),smoothstep(ground+.002,ground-.002,uv.y));
for(int L=0;L<4;L++){float fl=float(L);float s=30.-fl*6.5;float sp=.025+fl*.016;
vec2 q=p*s;q.y+=T*sp*s;q.x+=sin(T*.25+q.y*.13+fl*2.)*.5;
vec2 id=floor(q);vec2 f=fract(q)-.5;vec2 h=h22(id+fl*13.);
if(h.x>.66+fl*.03){float r=.05+fl*.03;float soft=fl*.35;float room=max(.48-r*(1.+soft),0.);
vec2 o=(h-.5)*1.4*room;o.x+=sin(T*(.4+h.y*.5)+h.x*6.28)*.3*room;
float d=length(f-o);
col+=vec3(.90,.93,1.)*smoothstep(r*(1.+soft),r*(.15),d)*(.24+fl*.05)*(1.-soft*.45);}}
gl_FragColor=vec4(dither(col),1.);}`;

// Fireflies: slow glowing points wandering and pulsing over a misty forest clearing at night.
const fireflies = `
void main(){vec2 uv=gl_FragCoord.xy/R;float as=R.x/R.y;vec2 p=vec2(uv.x*as,uv.y);
vec3 col=mix(vec3(.05,.13,.13),vec3(.012,.03,.05),smoothstep(.1,1.,uv.y));
col+=vec3(.16,.18,.14)*exp(-length(p-vec2(as*.74,.86))*4.)*.7;
col+=vec3(.62,.64,.55)*smoothstep(.032,.024,length(p-vec2(as*.74,.86)))*.45;
float t1=.30+.07*fbm(vec2(p.x*2.2,1.))+.04*fbm(vec2(p.x*9.,2.));
col=mix(col,vec3(.03,.08,.08),smoothstep(t1+.003,t1-.003,uv.y));
float fog=fbm(vec2(p.x*1.2+T*.015,p.y*4.+T*.01));col+=vec3(.07,.12,.11)*fog*exp(-abs(uv.y-.26)*7.)*.9;
float t2=.15+.06*fbm(vec2(p.x*3.+7.,3.))+.03*fbm(vec2(p.x*14.,4.));
col=mix(col,vec3(.012,.035,.035),smoothstep(t2+.003,t2-.003,uv.y));
float g=.05+.03*fbm(vec2(p.x*6.,5.))+.015*abs(sin(p.x*60.))*fbm(vec2(p.x*30.,6.));
col=mix(col,vec3(.004,.014,.014),smoothstep(g+.003,g-.003,uv.y));
for(int i=0;i<28;i++){float fi=float(i);vec2 h=h22(vec2(fi*2.1,1.3));vec2 k=h22(vec2(fi,7.7));
vec2 c=vec2(h.x*as,.04+.5*h.y*h.y+.05);
c+=vec2(.09*sin(T*(.06+.05*k.x)+fi),.05*sin(T*(.08+.04*k.y)+fi*1.7));
c+=vec2(.02*sin(T*.5*k.y+fi*3.),.018*cos(T*.43*k.x+fi));
float blink=smoothstep(.15,1.,.5+.5*sin(T*(.3+.35*k.x)+k.y*6.28));
float d=length(p-c);
float glow=exp(-d*d*12000.)*1.1+exp(-d*45.)*.28+exp(-d*12.)*.05;
col+=mix(vec3(.75,1.,.38),vec3(1.,.86,.42),k.y)*glow*blink*(.55+.45*h.y);}
gl_FragColor=vec4(dither(col),1.);}`;

// Dusk clouds: two layers of soft clouds drifting across a violet-to-peach sunset, lit warm from below by a sun
// sitting just under the horizon.
const clouds = `
void main(){vec2 uv=gl_FragCoord.xy/R;float as=R.x/R.y;vec2 p=vec2(uv.x*as,uv.y);
vec3 top=vec3(.09,.08,.22),mid=vec3(.36,.17,.33),low=vec3(.72,.34,.27);
vec3 col=mix(low,mid,smoothstep(0.,.45,uv.y));col=mix(col,top,smoothstep(.38,1.,uv.y));
vec2 sun=vec2(as*.62,.02);float sd=length((p-sun)*vec2(1.,1.6));
col+=vec3(1.,.62,.36)*exp(-sd*3.)*.5+vec3(1.,.74,.52)*exp(-sd*14.)*.22;
for(int L=0;L<3;L++){float fl=float(L);
vec2 q=vec2(p.x*(.55+fl*.35)+T*(.006+fl*.006)+fl*7.,p.y*(3.2+fl*1.4)-fl*1.3);
float w=fbm(q*.5+vec2(T*.004,fl));float n=fbm(q+w*.9);float n2=fbm(q+w*.9+vec2(.05,-.09));
float band=smoothstep(.0,.2,uv.y-.06-fl*.05)*smoothstep(1.05,.5,uv.y);
float dens=smoothstep(.40,.62,n)*band;
float lit=clamp((n-n2)*7.+.45,0.,1.);
vec3 dark=mix(vec3(.22,.11,.24),vec3(.11,.08,.22),smoothstep(.3,.9,uv.y));
vec3 rim=vec3(1.,.62,.45)*(.55+.6*exp(-sd*1.2));
vec3 cc=mix(dark,rim,lit*lit*(1.-.5*smoothstep(.4,.9,uv.y)));
col=mix(col,cc,dens*(.9-fl*.2));}
gl_FragColor=vec4(dither(col),1.);}`;

// Lava lamp: seven warm metaballs rising and sinking slowly through a deep plum glass, glowing softly.
const lava = `
void main(){vec2 uv=gl_FragCoord.xy/R;float as=R.x/R.y;vec2 p=vec2(uv.x*as,uv.y);
vec3 col=mix(vec3(.13,.04,.12),vec3(.04,.02,.08),uv.y);
col+=vec3(.22,.06,.08)*exp(-uv.y*3.)*.7;
float f=0.;
for(int i=0;i<7;i++){float fi=float(i);vec2 h=h22(vec2(fi*1.9,5.));
float r=.08+.07*h.x;
vec2 c=vec2((.08+.84*h.y)*as+.07*sin(T*.09+fi*2.),.5+.55*sin(T*(.03+.025*h.x)+fi*1.7));
vec2 d=p-c;f+=r*r/(dot(d,d)+1e-4);}
float body=smoothstep(.85,1.15,f);
float glow=smoothstep(.2,1.,f);
vec3 hot=mix(vec3(.70,.22,.26),vec3(.86,.45,.30),clamp((f-1.)*.3,0.,1.));
hot=mix(hot,vec3(.62,.18,.42),uv.y*.8);
col+=hot*glow*.18;col=mix(col,hot*.82,body*.85);
col+=vec3(1.,.8,.7)*smoothstep(2.5,5.,f)*.06;
gl_FragColor=vec4(dither(col),1.);}`;

// Waves: layered swells, like cut paper, rolling gently from a pale dawn horizon into a deep blue sea.
const waves = `
void main(){vec2 uv=gl_FragCoord.xy/R;float as=R.x/R.y;float x=uv.x*as;
vec3 col=mix(vec3(.30,.34,.50),vec3(.07,.10,.24),smoothstep(.58,1.,uv.y));
col+=vec3(.36,.22,.18)*exp(-abs(uv.y-.62)*9.)*.5;
for(int i=0;i<7;i++){float fi=float(i);float k=fi/6.;
float base=.6-k*.56;
float y=base+.018*(1.+k)*sin(x*(2.1-k*.6)+T*(.20+.07*fi)+fi*1.9)+.01*(1.+k)*sin(x*(5.3+fi)-T*(.33+.05*fi)+fi);
vec3 c=mix(vec3(.26,.42,.58),vec3(.03,.08,.20),k);
float shade=exp(-max(uv.y-y,0.)*60.)*.22;
col=mix(col,col*(1.-shade),step(y,uv.y));
float m=smoothstep(y+.0035,y-.0035,uv.y);
col=mix(col,c+vec3(.05)*smoothstep(y-.05,y,uv.y),m);}
gl_FragColor=vec4(dither(col),1.);}`;

// Embers: sparks rising and flickering from a campfire glow at the bottom of a deep night.
const embers = `
void main(){vec2 uv=gl_FragCoord.xy/R;float as=R.x/R.y;vec2 p=vec2(uv.x*as,uv.y);float fx=as*.5;
vec3 col=mix(vec3(.11,.045,.035),vec3(.018,.014,.03),smoothstep(0.,.75,uv.y));
col+=vec3(1.,.40,.12)*exp(-length((p-vec2(fx,-.14))*vec2(.8,1.5))*2.4)*(.78+.06*sin(T*3.1)+.04*sin(T*7.3));
col+=vec3(1.,.66,.30)*exp(-length((p-vec2(fx,-.06))*vec2(1.1,2.))*7.)*.3;
for(int L=0;L<3;L++){float fl=float(L);float s=9.+fl*7.;
vec2 q=p*s;q.y-=T*(.05+fl*.025)*s;q.x+=sin(q.y*.3+T*.6+fl*2.)*.7;
vec2 id=floor(q);vec2 f=fract(q)-.5;vec2 h=h22(id+fl*31.);
if(h.x>.78){vec2 o=(h-.5)*.5;float d=length(f-o);
float spread=exp(-abs(p.x-fx)*(3.2-2.4*uv.y))*smoothstep(1.,.05,uv.y);
float flick=.55+.45*sin(T*(5.+h.y*6.)+h.x*40.);
col+=mix(vec3(1.,.48,.16),vec3(1.,.78,.42),h.y)*(smoothstep(.13,0.,d)+exp(-d*9.)*.18)*spread*flick*(1.-fl*.22);}}
gl_FragColor=vec4(dither(col),1.);}`;

// Lagoon: shifting caustic light on the floor of clear, shallow teal water, with soft light shafts from above.
const lagoon = `
float cells(vec2 p,float t){vec2 i=floor(p),f=fract(p);float d1=8.,d2=8.;
for(int y=-1;y<=1;y++)for(int x=-1;x<=1;x++){vec2 g=vec2(float(x),float(y));vec2 o=h22(i+g);
o=.5+.42*sin(t+6.2831*o);float d=length(g+o-f);if(d<d1){d2=d1;d1=d;}else if(d<d2){d2=d;}}
return d2-d1;}
void main(){vec2 uv=gl_FragCoord.xy/R;float as=R.x/R.y;vec2 p=vec2(uv.x*as,uv.y);
vec3 col=mix(vec3(.04,.25,.29),vec3(.02,.10,.16),smoothstep(0.,1.,uv.y));
vec2 q=p*3.+vec2(fbm(p*1.2+T*.04),fbm(p*1.2-T*.035))*1.1;
float c1=1.-smoothstep(0.,.11,cells(q,T*.3));
float c2=1.-smoothstep(0.,.11,cells(q*1.4+3.,T*.26+2.));
float caustic=pow(c1,4.)*.55+pow(c2,4.)*.35+c1*c2*.6;
caustic*=.55+.45*fbm(p*2.+T*.03);
col+=vec3(.55,.95,.9)*caustic*(.07+.1*(1.-uv.y));
float rays=pow(max(0.,sin((p.x+p.y*.35)*7.+T*.12)*.5+.5),6.)*.5+pow(max(0.,sin((p.x+p.y*.35)*13.-T*.09)*.5+.5),8.)*.35;
col+=vec3(.35,.7,.7)*rays*smoothstep(.2,1.,uv.y)*.16;
gl_FragColor=vec4(dither(col),1.);}`;

export const SCENES: Record<AnimatedBackground, { source: string; scale: number; fps: number; t0: number }> = {
  aurora: { source: aurora, scale: 0.5, fps: 24, t0: 40 },
  flow: { source: flow, scale: 0.4, fps: 24, t0: 30 },
  bokeh: { source: bokeh, scale: 0.5, fps: 24, t0: 20 },
  night: { source: night, scale: 0.6, fps: 24, t0: 8 },
  rain: { source: rain, scale: 0.6, fps: 30, t0: 25 },
  snow: { source: snow, scale: 0.6, fps: 30, t0: 15 },
  fireflies: { source: fireflies, scale: 0.6, fps: 30, t0: 12 },
  clouds: { source: clouds, scale: 0.45, fps: 24, t0: 60 },
  lava: { source: lava, scale: 0.5, fps: 24, t0: 35 },
  waves: { source: waves, scale: 0.6, fps: 24, t0: 10 },
  embers: { source: embers, scale: 0.6, fps: 30, t0: 20 },
  lagoon: { source: lagoon, scale: 0.45, fps: 24, t0: 14 },
};
