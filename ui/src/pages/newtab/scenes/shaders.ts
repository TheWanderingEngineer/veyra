// Fragment shaders of the animated new tab backgrounds (GLSL ES 1.00, WebGL 1). Everything is generated from math:
// no textures, images or downloads. Each scene draws one full-screen triangle, at the display's own resolution
// where it has fine detail and at a reduced one (upscaled by CSS) where it is soft (SCENES below).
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
vec3 dither(vec3 c){return c+(fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(.06711056,.00583715))))-.5)/128.;}
mat2 rot(float a){float c=cos(a),s=sin(a);return mat2(c,-s,s,c);}
`;

// Aurora: green-to-violet curtains with vertical rays over a deep polar night, a sprinkle of stars, a dark
// horizon. Three ribbon layers meander slowly; the rays drift along each ribbon.
const aurora = `
float star(vec2 fc){fc*=600./R.y;vec2 c=floor(fc/5.);vec2 f=fract(fc/5.)-.5;float h=h21(c);if(h<.93)return 0.;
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
float stars(vec2 fc,float s,float th){fc*=600./R.y;vec2 c=floor(fc/s);vec2 f=fract(fc/s)-.5;float h=h21(c);if(h<th)return 0.;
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
col+=vec3(.92,.94,1.)*stars(q+R*.5,3.,.965)*.9;
col+=vec3(1.,.95,.86)*stars(q+R*.5+50.,7.,.975)*(1.+band);
float P=13.;float k=floor(T/P);float lt=fract(T/P)*P;vec2 sh=h22(vec2(k,2.));
if(lt<1.1){vec2 s0=vec2(.25+.6*sh.x,.62+.3*sh.y)*vec2(as,1.);vec2 dir=normalize(vec2(-.8,-.35));
vec2 pp=vec2(uv.x*as,uv.y)-s0-dir*lt*.55;float al=dot(pp,dir);float pe=length(pp-dir*al);
col+=vec3(.9,.95,1.)*smoothstep(.004,0.,pe)*smoothstep(-.16,0.,al)*step(al,0.)*sin(lt/1.1*3.1416)*.8;}
float hill=.1+.05*fbm(vec2(uv.x*as*1.6,1.))+.025*sin(uv.x*as*2.);
col=mix(col,vec3(.008,.01,.024),smoothstep(hill+.003,hill-.003,uv.y));
col+=vec3(.07,.06,.12)*exp(-abs(uv.y-hill)*18.)*.5;
gl_FragColor=vec4(dither(col),1.);}`;

// Rain on glass (design v2): a night street far out of focus behind a misted window. Water on the glass is a
// lens: small resting drops that swell and dry, and running drops that fall in fits and starts along a meandering
// path, wipe a clear trail through the mist and leave beads behind. Each drop shows the street sharp, small and
// upside down, with a dark rim and a highlight. Drawn at the display's own resolution.
const rain = `
vec3 street(vec2 p,float s){float as=R.x/R.y;
vec3 c=mix(vec3(.032,.042,.072),vec3(.008,.012,.028),smoothstep(-.1,1.,p.y));
c+=vec3(.20,.11,.06)*exp(-max(p.y,0.)*3.2)*.5;
for(int i=0;i<26;i++){float fi=float(i);vec2 h=h22(vec2(fi*1.31,4.17));float k=h21(vec2(fi,9.3));
vec2 q=vec2(h.x*(as+.4)-.2,.15+.52*h.y*h.y);
if(k>.62)q.x=mod(q.x+T*(.010+.022*k)*(h.y>.5?1.:-1.)+.3,as+.6)-.3;
float r=(.02+.05*k)*(1.+s*120.);
vec2 d=p-q;float l=length(d);
vec3 lc=k<.3?vec3(1.,.60,.26):k<.55?vec3(1.,.30,.24):k<.78?vec3(.28,.80,.88):vec3(1.,.90,.74);
float disc=smoothstep(r,r*(.82-min(.78,s*70.)),l);
float e=(.5+.5*h.y)*(.86+.14*sin(T*.9+fi*2.3))*.0034/(r*r+.0014);
c+=lc*(disc*e+exp(-l*7.)*(.03+s*5.));
c+=lc*exp(-abs(d.x)/(r*.8))*smoothstep(0.,-.35,d.y)*smoothstep(-.7,-.1,d.y)*smoothstep(.22,.04,p.y)*e*.3;}
return c;}
float path(float y,vec2 h){return .006*sin(y*31.+h.y*20.)+.003*sin(y*77.+h.x*9.);}
void main(){vec2 uv=gl_FragCoord.xy/R;float as=R.x/R.y;vec2 p=vec2(uv.x*as,uv.y);
float m=0.,clear=0.;vec2 n=vec2(0.),sn=vec2(9.);
for(int L=0;L<3;L++){float fl=float(L);float g=fl<.5?8.5:fl<1.5?19.:36.;
vec2 q=p*g+fl*17.3;vec2 id=floor(q);vec2 f=fract(q)-.5;vec2 h=h22(id+fl*31.);
float life=fract(T*(.022+.02*h.x)/(3.-fl)+h.y*9.);
float r=(.07+.13*h.x)*smoothstep(0.,.12,life)*smoothstep(1.,.72,life)*step(fl<.5?.7:.4+fl*.07,h.y);
vec2 d=f-(h22(id+7.+fl)-.5)*.5;d.y*=1.+.3*h.x;
float w=smoothstep(r,r*.6,length(d));
if(w>m){m=w;n=-d/g*9.*w;sn=d/max(r,.001);}}
for(int L=0;L<3;L++){float fl=float(L);float cols=7.+fl*4.;
float ci=floor(p.x*cols+fl*.37);vec2 h=h22(vec2(ci,fl*7.+3.));
if(h.x<.6){float ph=fract(T*(.045+.06*h.y)+h.x*13.);
float y=1.2-1.45*(ph+.04*sin(ph*37.+h.y*6.)*(1.-ph));
float bx=(ci+.5-fl*.37)/cols+(h.y-.5)*.3/cols;
float rr=(.012+.009*h.y)*(1.-.25*fl);
vec2 d=vec2(p.x-bx-path(y,h),p.y-y);d.y*=d.y>0.?.6:1.;
float w=smoothstep(rr,rr*.55,length(d));
if(w>m){m=w;n=-d*11.*w;sn=d/rr;}
float ab=p.y-y;float tx=p.x-bx-path(p.y,h);
float tr=smoothstep(rr*.95,rr*.3,abs(tx))*smoothstep(0.,.02,ab)*smoothstep(.6,.04,ab);
clear=max(clear,tr);
float by=floor(p.y*70.+h.y*7.);float bh=h21(vec2(ci+fl*9.,by));
float cy=(by+.5-h.y*7.)/70.;float br=rr*(.16+.3*bh)*smoothstep(.55,.02,ab)*step(.5,bh)*step(.012,ab);
vec2 bd=vec2(p.x-bx-path(cy,h)-(bh-.75)*rr,p.y-cy);
float bw=smoothstep(br,br*.5,length(bd));
if(bw>m){m=bw;n=-bd*6.*bw;sn=bd/max(br,.0005);}}}
float fog=(1.-max(m,clear*.9))*(.9+.1*noise(p*170.));
vec3 col=street(p+n,mix(.0012,.011,fog));
col=mix(col,col*.74+vec3(.040,.047,.062),fog*.6);
col*=1.+.6*m;
col*=1.-.4*m*(1.-m)*4.;
col+=vec3(.85,.92,1.)*(smoothstep(.34,0.,length(sn-vec2(-.34,.42)))*.8+smoothstep(.55,.95,length(sn))*smoothstep(-.1,-.9,sn.y)*.22)*m;
col*=1.-.25*smoothstep(.4,1.2,length((uv-.5)*vec2(1.1,1.)));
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

// scale: the share of the display's resolution a scene is drawn at. Scenes with fine detail (drops, stars, flakes,
// sparks, wave edges) are drawn at the display's own resolution; soft, out-of-focus ones look the same at less and
// stay cheap. fps: 60 where things visibly fall or rise, 30 for slow drifts (runner.ts paces frames to the display).
export const SCENES: Record<AnimatedBackground, { source: string; scale: number; fps: number; t0: number }> = {
  aurora: { source: aurora, scale: 0.75, fps: 30, t0: 40 },
  flow: { source: flow, scale: 0.5, fps: 30, t0: 30 },
  bokeh: { source: bokeh, scale: 0.75, fps: 30, t0: 20 },
  night: { source: night, scale: 1, fps: 30, t0: 8 },
  rain: { source: rain, scale: 1, fps: 60, t0: 25 },
  snow: { source: snow, scale: 1, fps: 60, t0: 15 },
  fireflies: { source: fireflies, scale: 1, fps: 30, t0: 12 },
  clouds: { source: clouds, scale: 0.6, fps: 30, t0: 60 },
  lava: { source: lava, scale: 0.75, fps: 30, t0: 35 },
  waves: { source: waves, scale: 1, fps: 30, t0: 10 },
  embers: { source: embers, scale: 1, fps: 60, t0: 20 },
  lagoon: { source: lagoon, scale: 0.75, fps: 30, t0: 14 },
};
