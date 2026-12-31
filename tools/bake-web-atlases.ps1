param($root,$web)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
$code=@'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class WebAtlas {
 public static void Bake(string file,string output,int size,bool star){
 using(var b=new Bitmap(file)){
 int w=b.Width,h=b.Height,k=w/size,oh=h/k;
 var p=b.LockBits(new Rectangle(0,0,w,h),ImageLockMode.ReadOnly,PixelFormat.Format32bppArgb);
 try {
 using(var rgb=new Bitmap(size,oh,PixelFormat.Format32bppArgb))
 using(var alpha=new Bitmap(size,oh,PixelFormat.Format32bppArgb)){
 var r=rgb.LockBits(new Rectangle(0,0,size,oh),ImageLockMode.WriteOnly,PixelFormat.Format32bppArgb);
 var a=alpha.LockBits(new Rectangle(0,0,size,oh),ImageLockMode.WriteOnly,PixelFormat.Format32bppArgb);
 byte[][] lines=new byte[k][];for(int j=0;j<k;j++)lines[j]=new byte[w*4];
 byte[] color=new byte[size*4],lights=new byte[size*4];
 double[] decoded=new double[256];for(int i=0;i<256;i++)decoded[i]=Math.Pow(2,14.0*i/255)-1;
 for(int y=0;y<oh;y++){
  for(int j=0;j<k;j++)Marshal.Copy(IntPtr.Add(p.Scan0,(y*k+j)*p.Stride),lines[j],0,w*4);
  for(int x=0;x<size;x++){
    double B=0,G=0,R=0,A=0;for(int j=0;j<k;j++)for(int i=0;i<k;i++){int at=(x*k+i)*4;var s=lines[j];B+=star?decoded[s[at]]:s[at];G+=star?decoded[s[at+1]]:s[at+1];R+=star?decoded[s[at+2]]:s[at+2];A+=s[at+3];}
    int n=k*k,loc=x*4;
    Func<double,byte> quant=v=>(byte)Math.Max(0,Math.Min(255,Math.Round(star?Math.Log(v/n+1,2)*255/14:v/n)));
    color[loc]=quant(B);color[loc+1]=quant(G);color[loc+2]=quant(R);color[loc+3]=255;
    lights[loc]=lights[loc+1]=lights[loc+2]=(byte)Math.Round(A/n);lights[loc+3]=255;
  }
  Marshal.Copy(color,0,IntPtr.Add(r.Scan0,y*r.Stride),color.Length);
  Marshal.Copy(lights,0,IntPtr.Add(a.Scan0,y*a.Stride),lights.Length);
 }
 rgb.UnlockBits(r);alpha.UnlockBits(a);
 rgb.Save(output+(star?"galaxy_":"earth_rgb_")+size+".png",ImageFormat.Png);
 if(!star)alpha.Save(output+"earth_light_"+size+".png",ImageFormat.Png);
 }
 }finally{b.UnlockBits(p);}
 }
 }
}
'@
Add-Type -TypeDefinition $code -ReferencedAssemblies System.Drawing
foreach($s in @(2048,4096,8192)){[WebAtlas]::Bake("$root\assets\Earth_city.png","$web\assets\",$s,$false);Write-Output "Earth $s done"}
[WebAtlas]::Bake("$root\assets\Milkway.png","$web\assets\",2048,$true)
Write-Output "Galaxy done"