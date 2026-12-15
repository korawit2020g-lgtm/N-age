"""Build offline display translations from a read-only N-age item catalog export."""
import json,re,sys
from pathlib import Path
HERE=Path(__file__).resolve().parent
catalog=json.loads(Path(sys.argv[1]).read_text(encoding='utf-8-sig'))
def pairs(name):
 result={}
 for line in (HERE/name).read_text(encoding='utf-8-sig').splitlines():
  if not line or line.startswith('#'):continue
  key,value=line.split('\t',1)
  assert key not in result,key
  result[key]=value
 return result
words=pairs('item-words.tsv');themes=pairs('clothing-themes.tsv')
parts={'护目镜':'แว่นกันฝุ่น','头盔':'หมวกเกราะ','小蛮靴':'รองเท้าบูท','头巾':'ผ้าโพกศีรษะ','战甲':'เกราะรบ','护腿':'สนับขา','上装':'เสื้อ','上衣':'เสื้อ','风衣':'เสื้อคลุม','披风':'เสื้อคลุม','下装':'ชุดท่อนล่าง','下衣':'ชุดท่อนล่าง','套靴':'รองเท้าบูท','眼镜':'แว่นตา','面具':'หน้ากาก','裤子':'กางเกง','头':'หมวก','帽':'หมวก','盔':'หมวกเกราะ','镜':'แว่นตา','靴':'รองเท้าบูท','鞋':'รองเท้า','服':'ชุด','衣':'เสื้อ','裤':'กางเกง','裙':'กระโปรง'}
untranslated=set()
def translate(original):
 text=original.strip()
 if text in words:return words[text]
 upgrades=''.join(re.findall(r'\+\d*',text));text=re.sub(r'\+\d*','',text).strip()
 gender=''
 for old,new in [('(男)',' (ชาย)'),('(女)',' (หญิง)'),('(粉)',' (สีชมพู)'),('(黄)',' (สีเหลือง)')]:
  if old in text:text=text.replace(old,'');gender+=new
 if text in words:return words[text]+gender+upgrades
 match=re.fullmatch(r'(下|头|眼|鞋)(\d+)',text)
 if match:return {'下':'ชุดท่อนล่าง','头':'หมวก','眼':'แว่นตา','鞋':'รองเท้า'}[match[1]]+' รุ่น '+match[2]+gender+upgrades
 match=re.fullmatch(r'(\d+)级(枪|权杖)',text)
 if match:return {'枪':'ปืน','权杖':'คทา'}[match[2]]+' ระดับ '+match[1]+gender+upgrades
 for part,thai in parts.items():
  if text.endswith(part) and text[:-len(part)] in themes:return thai+themes[text[:-len(part)]]+gender+upgrades
 match=re.fullmatch(r'彩虹机车\((白|紫|红|绿|蓝|黑)\)(钥匙)?',text)
 if match:return ('กุญแจ' if match[2] else '')+'มอเตอร์ไซค์สายรุ้งสี'+{'白':'ขาว','紫':'ม่วง','红':'แดง','绿':'เขียว','蓝':'น้ำเงิน','黑':'ดำ'}[match[1]]+gender+upgrades
 for key in sorted(words,key=len,reverse=True):
  if key in text:text=text.replace(key,words[key])
 for key in sorted(themes,key=len,reverse=True):
  if key in text:text=text.replace(key,themes[key])
 if re.search('[\u3400-\u9fff]',text):untranslated.add(original)
 return text+gender+upgrades
names={r['ItemName']:translate(r['ItemName']) for r in catalog['items']}
(HERE/'untranslated.json').write_text(json.dumps(sorted(untranslated),ensure_ascii=False,indent=2),encoding='utf-8')
output={'names':names,'items':{str(r['ItemID']):names[r['ItemName']] for r in catalog['items']}}
(HERE/'ThaiItems.json').write_text(json.dumps(output,ensure_ascii=False,separators=(',',':')),encoding='utf-8')
print(json.dumps({'items':len(catalog['items']),'names':len(names),'untranslated':len(untranslated)},ensure_ascii=False))
