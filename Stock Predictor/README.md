# 📈 Stock Prediction Web App

A Python-based stock prediction web application built with **Streamlit**. The app retrieves historical stock data using **yFinance**, visualizes prices with **Plotly**, and uses **Meta Prophet** to generate future stock price forecasts.

> ⚠️ **Disclaimer:** This project is for educational purposes only and is not financial advice.

## 🚀 Features

* 🔎 Enter any stock ticker supported by Yahoo Finance
* 📊 View historical stock data
* 📈 Interactive Open/Close price charts
* 📅 Choose a prediction period of 1–4 years
* 🤖 Generate forecasts using Meta Prophet
* 📉 View predicted stock prices
* ❌ Handles invalid or unavailable ticker symbols

## 🛠️ Technologies

* **Python**
* **Streamlit** — Web application
* **yFinance** — Stock market data
* **Pandas** — Data processing
* **Plotly** — Interactive visualizations
* **Meta Prophet** — Time-series forecasting

## ⚙️ How It Works

```text
User enters stock ticker
          ↓
     Yahoo Finance
          ↓
 Historical Stock Data
          ↓
    Data Processing
       ↙       ↘
Plotly Chart   Prophet Model
                  ↓
            Future Forecast
                  ↓
          Prediction Graph
```

The app downloads historical stock data, displays the Open and Close prices, and uses the closing price data to train a Prophet forecasting model.

## 💻 Installation

Clone the repository:

```bash
git clone https://github.com/YOUR-USERNAME/YOUR-REPOSITORY.git
cd YOUR-REPOSITORY
```

Create and activate a virtual environment:

```bash
python3 -m venv .venv
source .venv/bin/activate
```

Install the dependencies:

```bash
pip install -r requirements.txt
```

Run the application:

```bash
streamlit run StockPredictor.py
```

The app will open locally at:

```text
http://localhost:8501
```

## 🧠 What I Learned

* Python virtual environments and package management
* Working with financial datasets
* Pandas data processing
* Interactive visualization with Plotly
* Building web apps with Streamlit
* Time-series forecasting with Prophet
* Debugging Python libraries and compatibility issues
* Using Git and GitHub for project management

This project was created as a learning exercise using educational material, with additional debugging and modifications to make it work with my development environment.

## 🔮 Future Improvements

* Add technical indicators
* Add custom date ranges
* Compare multiple stocks
* Experiment with other forecasting models
* Improve the user interface
* Deploy the application online

## 👨‍💻 Author

**Koushik Khan**

Interested in **AI, robotics, computer vision, software engineering, and mechanical engineering**.
