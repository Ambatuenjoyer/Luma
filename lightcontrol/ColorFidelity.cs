using System;
namespace GoveeDreamView
{
    internal static class ColorFidelity
    {
        static double Linear(double x) => x <= .04045 ? x/12.92 : Math.Pow((x+.055)/1.055,2.4);
        static double Encode(double x) => 255*(x <= .0031308 ? 12.92*x : 1.055*Math.Pow(x,1/2.4)-.055);
        static double Cube(double x) => x*x*x;
        static double Clamp(double x) => Math.Max(0,Math.Min(1,x));
        static double Smooth(double x) { x=Clamp(x); return x*x*(3-2*x); }
        static void Inverse(double L,double a,double b,out double r,out double g,out double blue)
        {
            double l=Cube(L+.3963377774*a+.2158037573*b), m=Cube(L-.1055613458*a-.0638541728*b), s=Cube(L-.0894841775*a-1.291485548*b);
            r=4.0767416621*l-3.3077115913*m+.2309699292*s;
            g=-1.2684380046*l+2.6097574011*m-.3413193965*s;
            blue=-.0041960863*l-.7034186147*m+1.707614701*s;
        }
        static bool InGamut(double r,double g,double b) => r>=-1e-7 && g>=-1e-7 && b>=-1e-7 && r<=1.0000001 && g<=1.0000001 && b<=1.0000001;
        public static void Transform(double r,double g,double b,double threshold,out double red,out double green,out double blue, double greenChroma = 1, double blueChroma = 1)
        {
            double peak=Math.Max(r,Math.Max(g,b));
            if (peak<=threshold) { red=green=blue=0; return; }
            r=Linear(r/255); g=Linear(g/255); b=Linear(b/255);
            double l=Math.Pow(.4122214708*r+.5363325363*g+.0514459929*b,1.0/3), m=Math.Pow(.2119034982*r+.6806995451*g+.1073969566*b,1.0/3), s=Math.Pow(.0883024619*r+.2817188376*g+.6299787005*b,1.0/3);
            double L=.2104542553*l+.793617785*m-.0040720468*s, a=1.9779984951*l-2.428592205*m+.4505937099*s, bb=.0259040371*l+.7827717662*m-.808675766*s;
            double c=Math.Sqrt(a*a+bb*bb), relative=c/Math.Max(.001,L);
            double shadow=Smooth((peak-threshold)/Math.Max(1,50-threshold));
            double gain=.72+.28*shadow + .055*Smooth((L-.35)/.3)*(1-Smooth((L-.8)/.2));
            double newL=Clamp(L*gain);
            double chromaGain=1+.18*Smooth((relative-.035)/.10)*(1-Smooth((relative-.15)/.22))*shadow;
            double hue = Math.Atan2(bb,a)*180/Math.PI;
            if (hue < 0) hue += 360;
            double gw = Math.Max(0,1-Math.Abs(hue-145)/65);
            double bw = Math.Max(0,1-Math.Abs(hue-265)/55);
            chromaGain *= 1 + gw*(greenChroma-1) + bw*(blueChroma-1);
            a*=newL/Math.Max(.001,L)*chromaGain; bb*=newL/Math.Max(.001,L)*chromaGain;
            double rr,gg,bl;
            Inverse(newL,a,bb,out rr,out gg,out bl);
            if (!InGamut(rr,gg,bl)) {
                double lo=0,hi=1;
                for(int i=0;i<14;i++) { double mid=(lo+hi)/2; Inverse(newL,a*mid,bb*mid,out rr,out gg,out bl); if(InGamut(rr,gg,bl)) lo=mid; else hi=mid; }
                Inverse(newL,a*lo,bb*lo,out rr,out gg,out bl);
            }
            double fade=Smooth((peak-threshold)/12);
            red=Encode(Clamp(rr))*fade; green=Encode(Clamp(gg))*fade; blue=Encode(Clamp(bl))*fade;
        }
    }
}
