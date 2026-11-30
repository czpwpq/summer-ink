/* Four-colour calendar face. Layout records also drive page/weather_face.js. */
#include "weather_plans.h"
typedef struct {int year,month,day,wday,style,accent,background;bool ready,cached;const char *city,*updated;double temp,lo[7],hi[7];int code,codes[7];char dates[7][11];int days;} WeatherFace;
static const char *face_months[]={"JANUARY","FEBRUARY","MARCH","APRIL","MAY","JUNE","JULY","AUGUST","SEPTEMBER","OCTOBER","NOVEMBER","DECEMBER"};
static const char *face_weeks[]={"星期日","星期一","星期二","星期三","星期四","星期五","星期六"};
static const char *face_condition(int n){return n==0?"晴":n<=3?"多云":n<=48?"雾":n<=67?"雨":n<=77?"雪":n<=82?"阵雨":n<=86?"阵雪":"雷雨";}
static int face_contrast(int c){return c==0||c==3?1:0;}
static void face_text(uint8_t *fb,int fw,int fh,int x,int y,const char *s,int scale,int c,int width,int align){
    char trim[128];int n=0,used=0;const unsigned char *p=(const unsigned char *)s;
    while(*p){int bytes=*p<128?1:(*p&0xe0)==0xc0?2:(*p&0xf0)==0xe0?3:4,advance=(*p<128?8:16)*scale;if(used+advance>width||n+bytes>=sizeof(trim))break;memcpy(trim+n,p,bytes);n+=bytes;p+=bytes;used+=advance;}
    trim[n]=0;if(align==1)x+=(width-used)/2;else if(align==2)x+=width-used;
    fontpack_text(fb,fw,fh,x,y,trim,scale,c,width,1);
}
static void face_circle(uint8_t *fb,int fw,int fh,int x,int y,int radius,int c){for(int y0=-radius;y0<=radius;y0++){int x0=radius;while(x0*x0+y0*y0>radius*radius)x0--;fontpack_rect(fb,fw,fh,x-x0,y+y0,2*x0+1,1,c);}}
static void face_icon(uint8_t *fb,int fw,int fh,int x,int y,int size,int code,int c,bool ready){
    #define IR(a,b,w,h) fontpack_rect(fb,fw,fh,x+(a)*size/32,y+(b)*size/32,(w)*size/32,(h)*size/32,c)
    #define IC(a,b,r) face_circle(fb,fw,fh,x+(a)*size/32,y+(b)*size/32,(r)*size/32,c)
    if(!ready){IR(6,15,4,3);IR(14,15,4,3);IR(22,15,4,3);}
    else if(code==0){IC(16,16,7);IR(15,1,2,5);IR(15,26,2,5);IR(1,15,5,2);IR(26,15,5,2);IR(4,4,3,3);IR(25,4,3,3);IR(4,25,3,3);IR(25,25,3,3);}
    else{IC(10,15,6);IC(18,11,8);IC(25,16,5);IR(5,15,25,8);if(code>48){IR(9,26,2,5);IR(17,25,2,5);IR(25,26,2,5);}if(code>3&&code<=48){IR(5,27,24,2);}}
    #undef IR
    #undef IC
}
static void face_value(const WeatherFace *d,int key,char *s,size_t n){
    switch(key){
    case 0:snprintf(s,n,"%02d",d->month);break;case 1:snprintf(s,n,"%d",d->year);break;
    case 2:snprintf(s,n,"%s",face_months[d->month-1]);break;case 3:snprintf(s,n,"%02d",d->day);break;
    case 4:snprintf(s,n,"%s",face_weeks[d->wday]);break;case 5:snprintf(s,n,"%s",d->city&&*d->city?d->city:"选择城市");break;
    case 6:if(d->ready)snprintf(s,n,"%d C",(int)floor(d->temp+.5));else snprintf(s,n,"-- C");break;
    case 7:snprintf(s,n,"%s",d->ready?face_condition(d->code):"尚未获取");break;
    case 8:if(d->days)snprintf(s,n,"%d / %d C",(int)floor(d->lo[0]+.5),(int)floor(d->hi[0]+.5));else snprintf(s,n,"-- / -- C");break;
    case 9:snprintf(s,n,"%d.%02d.%02d",d->year,d->month,d->day);break;
    case 10:snprintf(s,n,"%s%.5s%s",d->cached?"缓存 ":"",d->updated&&strlen(d->updated)>=16?d->updated+11:"--:--",d->ready?" 更新":" 等待天气");break;
    case 11:case 13:snprintf(s,n,"%d / %02d",d->year,d->month);break;
    case 12:if(d->days)snprintf(s,n,"今日温度  %d / %d C",(int)floor(d->lo[0]+.5),(int)floor(d->hi[0]+.5));else snprintf(s,n,"今日温度  -- / -- C");break;
    case 14:{struct tm t={.tm_year=d->year-1900,.tm_mon=d->month-1,.tm_mday=d->day-(d->wday+6)%7,.tm_hour=12};time_t epoch=mktime(&t);struct tm a,b;gmtime_r(&epoch,&a);epoch+=6*86400;gmtime_r(&epoch,&b);snprintf(s,n,"本周 %02d.%02d - %02d.%02d",a.tm_mon+1,a.tm_mday,b.tm_mon+1,b.tm_mday);break;}
    default:snprintf(s,n,"%s",weather_literals[key-32]);break;
    }
}
static void face_calendar(uint8_t *fb,int fw,int fh,const WeatherFace *d,const WeatherCommand *c,const int *col){
    int start=((d->wday+6)%7-(d->day-1)%7+7)%7,days=31;
    if(d->month==4||d->month==6||d->month==9||d->month==11)days=30;
    if(d->month==2)days=(d->year%4==0&&(d->year%100!=0||d->year%400==0))?29:28;
    const char *names[]={"一","二","三","四","五","六","日"};int row=(c->h-32)/6,week=(start+d->day-1)/7;
    for(int i=0;i<7;i++)face_text(fb,fw,fh,c->x+i*c->w/7,c->y,names[i],1,i>=5&&d->background==1&&col[2]?3:col[1],c->w/7,1);
    if(c->key)fontpack_rect(fb,fw,fh,c->x,c->y+32+week*row,c->w,row,col[2]);
    for(int i=1;i<=days;i++){int cell=start+i-1,x=c->x+(cell%7)*c->w/7,y=c->y+32+(cell/7)*row,ink=col[1];bool current=i==d->day,onweek=c->key&&cell/7==week;
        if(onweek)ink=col[3];else if(cell%7>=5&&d->background==1&&col[2])ink=3;
        if(current){int w=row-4;if(w>42)w=42;fontpack_rect(fb,fw,fh,x+(c->w/7-w)/2,y+2,w,row-4,onweek?col[1]:col[2]);ink=onweek?col[0]:col[3];}
        char text[8];snprintf(text,sizeof(text),"%d",i);face_text(fb,fw,fh,x,y+(row-16*c->c)/2,text,c->c,ink,c->w/7,1);
    }
}
static void weather_face_draw(uint8_t *fb,int fw,int fh,const WeatherFace *d){
    int bg=d->background,ac=d->accent;if(ac==bg)ac=face_contrast(bg);int col[]={bg,face_contrast(bg),ac,face_contrast(ac)};
    memset(fb,bg*0x55,fw*fh/4);fontpack_landscape(d->style>=3);
    const short *p=weather_plans[d->style];
    for(int i=p[0];i<p[0]+p[1];i++){const WeatherCommand *c=&weather_commands[i];int colour=col[c->c];
        if(c->op==0)fontpack_rect(fb,fw,fh,c->x,c->y,c->w,c->h,colour);
        else if(c->op==1){fontpack_rect(fb,fw,fh,c->x,c->y,c->w,c->h,colour);fontpack_rect(fb,fw,fh,c->x+2,c->y+2,c->w-4,c->h-4,col[0]);}
        else if(c->op==2){char value[128];face_value(d,c->key,value,sizeof(value));face_text(fb,fw,fh,c->x,c->y,value,c->h,colour,c->w,c->align);}
        else if(c->op==3)face_calendar(fb,fw,fh,d,c,col);
        else if(c->op==5)face_icon(fb,fw,fh,c->x,c->y,c->w,d->code,colour,d->ready);
        else for(int k=0;k<7;k++){int y=c->y+k*c->h;char value[40];snprintf(value,sizeof(value),"%s",k<d->days&&d->dates[k][0]?d->dates[k]+5:"--/--");if(k==0)snprintf(value,sizeof(value),"今天");
            face_text(fb,fw,fh,c->x,y+8,value,1,col[1],100,0);face_icon(fb,fw,fh,c->x+112,y+3,32,d->codes[k],col[2],k<d->days);
            face_text(fb,fw,fh,c->x+168,y+7,k<d->days?face_condition(d->codes[k]):"--",1,col[1],120,0);
            if(k<d->days)snprintf(value,sizeof(value),"%d / %d",(int)floor(d->lo[k]+.5),(int)floor(d->hi[k]+.5));else snprintf(value,sizeof(value),"-- / --");
            face_text(fb,fw,fh,c->x+c->w-128,y+4,value,2,col[1],128,2);if(k<6)fontpack_rect(fb,fw,fh,c->x,y+c->h-4,c->w,1,col[2]);
        }
    }
}
