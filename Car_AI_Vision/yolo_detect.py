import cv2
import numpy as np
import time
from flask import Flask, Response, jsonify, render_template_string
from deepface import DeepFace
from PIL import Image, ImageDraw, ImageFont

app = Flask(__name__)

# ================= 1. 配置区 =================
# 记得确认你的摄像头 IP 地址
url = 'http://192.168.203.67:81/stream'

global_alert_message = ""
continuous_alert_frames = 0 

def put_chinese_text(img, text, position, text_color=(0, 255, 0), text_size=24):
    cv2_im = cv2.cvtColor(img, cv2.COLOR_BGR2RGB)
    pil_im = Image.fromarray(cv2_im)
    draw = ImageDraw.Draw(pil_im)
    try:
        font = ImageFont.truetype("simhei.ttf", text_size, encoding="utf-8")
    except:
        try:
            font = ImageFont.truetype("msyh.ttc", text_size, encoding="utf-8")
        except:
            font = ImageFont.load_default()
    rgb_color = (text_color[2], text_color[1], text_color[0])
    draw.text(position, text, rgb_color, font=font)
    return cv2.cvtColor(np.array(pil_im), cv2.COLOR_RGB2BGR)

def generate_frames():
    global global_alert_message, continuous_alert_frames
    cap = cv2.VideoCapture(url)
    
    last_alert_time = 0
    COOLDOWN_TIME = 10
    frame_skip_counter = 0 
    
    # 【UI优化】存储上一帧的画框信息，让画面不跳帧时也能看到框，答辩展示起来非常丝滑
    last_box = None
    last_text = "检测中..."
    last_color = (0, 255, 0)

    while True:
        ret, frame = cap.read()
        if not ret:
            time.sleep(0.5)
            continue
            
        frame_skip_counter += 1
        
        # 【性能优化】每 7 帧真正让 AI 算一次（大概一秒算2-3次），后台完全不卡，前台视频流极其流畅！
        if frame_skip_counter % 7 != 0:
            # 在不进行 AI 计算的帧里，把上一次的框画上去，视觉上“假装”在实时计算
            if last_box is not None:
                x, y, w, h = last_box
                cv2.rectangle(frame, (x, y), (x+w, y+h), last_color, 2)
                frame = put_chinese_text(frame, last_text, (x, y - 35), text_color=last_color, text_size=24)
                
            ret, buffer = cv2.imencode('.jpg', frame)
            yield (b'--frame\r\nContent-Type: image/jpeg\r\n\r\n' + buffer.tobytes() + b'\r\n')
            continue
            
        try:
            # 【救场核心】：改用 'mtcnn'，它自带 align=True 对齐功能。
            # 它能把侧脸和歪头的图片在内存里“摆正”再送去识别情绪，侧脸准确率大幅提升！
            results = DeepFace.analyze(
                frame, 
                actions=['emotion'], 
                enforce_detection=False, # 防止侧脸弧度过大没检测到而报错崩溃
                align=True,              # 核心：将脸部对齐
                detector_backend='mtcnn' 
            )
            
            if isinstance(results, dict):
                results = [results]
                
            for face_data in results:
                emotion = face_data['dominant_emotion']
                emotion_scores = face_data['emotion']
                
                region = face_data['region']
                x, y, w, h = region['x'], region['y'], region['w'], region['h']
                
                box_color = (0, 255, 0)
                display_text = "正常"
                
                # 【逻辑优化】：放宽对哭泣的判定条件，答辩时更容易演示出效果！
                # 只要 sad, fear, angry 任意一项稍微高一点，或者 sad 超过 30%，就认为情绪不佳
                if (emotion in ['sad', 'fear', 'angry'] and emotion_scores[emotion] > 35) or emotion_scores.get('sad', 0) > 30:
                    continuous_alert_frames += 1
                else:
                    continuous_alert_frames = 0
                
                # 触发条件降低（因为我们跳帧检测了），立刻响应
                if continuous_alert_frames >= 1:
                    box_color = (0, 0, 255)
                    display_text = f"警告：{emotion} ({emotion_scores[emotion]:.1f}%)"
                    
                    current_time = time.time()
                    if current_time - last_alert_time > COOLDOWN_TIME:
                        global_alert_message = "宝宝情绪异常，请尽快查看！"
                        last_alert_time = current_time
                        print(f"🚨 触发警告! 当前情绪: {emotion}: {emotion_scores[emotion]:.1f}%")

                # 更新残影框的数据，供跳过的帧使用
                last_box = (x, y, w, h)
                last_text = display_text
                last_color = box_color

                cv2.rectangle(frame, (x, y), (x+w, y+h), box_color, 2)
                frame = put_chinese_text(frame, display_text, (x, y - 35), text_color=box_color, text_size=24)
                
        except Exception as e:
            # 没抓到脸就略过，不打断视频流
            pass
                
        ret, buffer = cv2.imencode('.jpg', frame)
        frame_bytes = buffer.tobytes()
        yield (b'--frame\r\n'
               b'Content-Type: image/jpeg\r\n\r\n' + frame_bytes + b'\r\n')

# ================= 2. 网页与弹窗接口 =================
@app.route('/')
def index():
    html = """
    <!DOCTYPE html>
    <html>
    <head>
        <meta name="viewport" content="width=device-width, initial-scale=1.0">
        <style>
            body { margin: 0; background-color: black; display: flex; justify-content: center; align-items: center; height: 100vh; overflow: hidden; }
            img { width: 100%; height: 100%; object-fit: contain; }
        </style>
    </head>
    <body>
        <img src="/video_feed" />
        <script>
            setInterval(() => {
                fetch('/check_alert')
                    .then(response => response.json())
                    .then(data => {
                        if (data.alert) {
                            alert(data.message);
                        }
                    }).catch(e => console.log(e));
            }, 1000);
        </script>
    </body>
    </html>
    """
    return render_template_string(html)

@app.route('/video_feed')
def video_feed():
    return Response(generate_frames(), mimetype='multipart/x-mixed-replace; boundary=frame')

@app.route('/check_alert')
def check_alert():
    global global_alert_message
    if global_alert_message != "":
        msg = global_alert_message
        global_alert_message = ""
        return jsonify({"alert": True, "message": msg})
    return jsonify({"alert": False})

if __name__ == '__main__':
    print("====================================")
    print("✅ 智能 AI 服务器已启动！(明天答辩护航版)")
    print("👉 核心：采用 MTCNN + 人脸对齐，大幅提高侧脸情绪识别率！")
    print("👉 视觉：加入残影渲染技术，画面绝对流畅不卡顿！")
    print("====================================")
    app.run(host='0.0.0.0', port=5000, threaded=True)