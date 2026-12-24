from PIL import Image, ImageDraw
import math
n=1024; im=Image.new('RGBA',(n,n)); d=ImageDraw.Draw(im); c=n/2
d.ellipse((20,20,n-20,n-20),fill='#8B9092'); d.ellipse((60,60,n-60,n-60),fill='#0E0F10')
def P(a,r): a=math.radians(a); return (c+r*math.cos(a),c+r*math.sin(a))
d.arc((120,120,n-120,n-120),340,405,fill='#E5322D',width=70)
for i in range(7):
    a=135+45*i
    d.line([P(a,300),P(a,400)],fill='#F1E8D2',width=46)
a=318; d.polygon([P(a,370),P(a+90,42),P(a+180,110),P(a-90,42)],fill='#FF5B1F'); d.ellipse((c-75,c-75,c+75,c+75),fill='#3A3F40')
im.resize((256,256),Image.LANCZOS).save('app.ico',sizes=[(16,16),(24,24),(32,32),(48,48),(64,64),(128,128),(256,256)])
