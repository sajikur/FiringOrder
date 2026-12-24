import sys,json,hashlib,os
b,o=int(sys.argv[1]),sys.argv[2];v=json.load(open('original/VERSIONE.json'))
f=lambda n:{'file':n,'sha256':hashlib.sha256(open(f'{o}/{n}','rb').read()).hexdigest(),'size':os.path.getsize(f'{o}/{n}')}
json.dump({'build':b,'versione':f'1.2.{b}','originale':v['commit'],'data':v['data'],'apk':f('FiringOrder.apk'),'exe':f('FiringOrder.exe')},open(f'{o}/versione.json','w'),indent=1)
